#include "pch.h"
#include "Server/Core/Src/Base/CrashDump.h"
#include "Server/Core/Src/Base/CoreException.h"
#include "Server/Core/Src/Thread/ThreadName.h"

// SDK 헤더는 쓰는 파일에만 둔다(pch.h 규칙). DbgHelp.h 는 windows.h 뒤에 와야 한다.
// clang-format off
#include <DbgHelp.h>
#include <ProcessSnapshot.h>
// clang-format on
#include <intrin.h>

#pragma comment(lib, "Dbghelp.lib")

namespace Core
{
    namespace
    {
        constexpr DWORD kTerminateCode{0xE0007E70};
        constexpr DWORD kAbortCode{0xE0007E71};
        constexpr DWORD kPureCallCode{0xE0007E72};
        constexpr DWORD kInvalidParameterCode{0xE0007E73};

        constexpr int32_t kMaxSameNameDumps = 100;
        // 덤프 이유 문구를 담는 칸(넘치면 자른다)
        constexpr size_t kReasonChars = 48;

        constexpr auto kMiniFlags =
            static_cast<MINIDUMP_TYPE>(MiniDumpWithDataSegs | MiniDumpWithHandleData | MiniDumpWithThreadInfo |
                                       MiniDumpWithUnloadedModules | MiniDumpWithIndirectlyReferencedMemory);
        constexpr auto kFullFlags =
            static_cast<MINIDUMP_TYPE>(MiniDumpWithFullMemory | MiniDumpWithFullMemoryInfo | MiniDumpWithHandleData |
                                       MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules);

        // 요청 칸 하나(mutex 로 하나씩). 이벤트(SetEvent/Wait)가 칸의 쓰기를 상대 스레드에 보이게 한다.
        class Dumper final
        {
        public:
            explicit Dumper(const CrashDumpOptions& options)
                : _directory(options.directory)
                , _crashKind(options.crashKind)
                , _afterCrash(options.afterCrash)
                , _afterCrashTimeout(static_cast<DWORD>(options.afterCrashTimeout.count()))
                , _request(::CreateEventW(nullptr, FALSE, FALSE, nullptr))
                , _done(::CreateEventW(nullptr, FALSE, FALSE, nullptr))
                , _afterCrashDone(::CreateEventW(nullptr, FALSE, FALSE, nullptr))
            {
                if (_request == nullptr || _done == nullptr || _afterCrashDone == nullptr)
                {
                    throw CoreException(ECoreErrorCode::SystemError,
                                        "CrashDump: CreateEvent 실패: " + std::to_string(::GetLastError()));
                }
                if (options.afterCrashTimeout.count() < 0 || options.afterCrashTimeout.count() >= INFINITE)
                {
                    throw CoreException(ECoreErrorCode::InvalidArgument, "CrashDump: afterCrashTimeout 범위 밖");
                }
                std::array<wchar_t, MAX_PATH> modulePathChars{};
                const auto length = ::GetModuleFileNameW(nullptr, modulePathChars.data(),
                                                         static_cast<DWORD>(modulePathChars.size()));
                _processName =
                    std::filesystem::path{std::wstring_view{modulePathChars.data(), length}}.stem().wstring();
                std::error_code error;
                // 크래시 때 만들지 않게 미리
                std::filesystem::create_directories(_directory, error);
                // 프로세스가 끝날 때까지 기다리기만 하므로 join 하지 않는다(종료 때 OS 가 거둔다)
                std::thread{[this] { Run(); }}.detach();
            }
            // 프로세스 끝까지 산다(크래시가 언제 올지 모른다)
            ~Dumper() = delete;
            Dumper(const Dumper&) = delete;
            Dumper& operator=(const Dumper&) = delete;
            Dumper(Dumper&&) = delete;
            Dumper& operator=(Dumper&&) = delete;

            [[nodiscard]] EDumpKind CrashKind() const noexcept { return _crashKind; }

            // method 는 exception 이 없을 때만 쓴다: 크래시는 어차피 끝날 프로세스라 바로(Direct) 쓴다.
            std::filesystem::path Write(const EDumpKind kind, const std::string_view reason,
                                        EXCEPTION_POINTERS* const exception,
                                        const EDumpMethod method = EDumpMethod::Direct)
            {
                const std::scoped_lock lock{_mutex};
                _kind = kind;
                _method = exception == nullptr ? method : EDumpMethod::Direct;
                _exception = exception;
                _threadId = ::GetCurrentThreadId();
                // 고정 크기 배열: 크래시 중에 할당하지 않는다
                _reasonChars.fill(L'\0');
                for (size_t i = 0; i < reason.size() && i + 1 < _reasonChars.size(); ++i)
                {
                    const auto c = reason[i];
                    const auto isSafe =
                        (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
                    _reasonChars[i] = isSafe ? static_cast<wchar_t>(c) : L'_';
                }
                ::SetEvent(_request);
                ::WaitForSingleObject(_done, INFINITE);
                if (exception != nullptr && _afterCrash != nullptr)
                {
                    // 시간이 지나면 콜백이 덜 끝났어도 돌아간다(프로세스가 끝나면서 덤프 스레드도 같이 끝난다)
                    ::WaitForSingleObject(_afterCrashDone, _afterCrashTimeout);
                }
                return _isWritten ? _path : std::filesystem::path{};
            }

            // 덤프 스레드 자신의 크래시는 덤프를 요청하지 않는다: 요청한 쪽이 _mutex 를 쥐고 이 스레드를
            // 기다리고 있을 수 있어 Write 가 영원히 끝나지 않는다.
            [[nodiscard]] bool IsDumpThread() const noexcept
            {
                return _dumpThreadId.load(std::memory_order_relaxed) == ::GetCurrentThreadId();
            }

        private:
            void Run()
            {
                _dumpThreadId.store(::GetCurrentThreadId(), std::memory_order_relaxed);
                SetCurrentThreadName("CrashDump");
                for (;;)
                {
                    ::WaitForSingleObject(_request, INFINITE);
                    _isWritten = TryWriteDumpFile();
                    // _done 뒤에는 요청 칸이 다음 요청으로 바뀔 수 있어 먼저 읽는다(크래시면 요청한 쪽이 아직 기다린다)
                    const auto isCrash = _exception != nullptr;
                    ::SetEvent(_done);
                    if (isCrash && _afterCrash != nullptr)
                    {
                        CallAfterCrash();
                        ::SetEvent(_afterCrashDone);
                    }
                }
            }

            void CallAfterCrash() const noexcept
            {
                try
                {
                    _afterCrash();
                }
                catch (...)
                {
                    static_cast<void>(std::fputs("CrashDump: afterCrash threw\n", stderr));
                }
            }

            // 던지면 이 스레드가 terminate 되고 요청한 쪽은 _done 을 영원히 기다리므로 실패로 바꾼다.
            bool TryWriteDumpFile() noexcept
            {
                try
                {
                    return TryWriteDumpFileMayThrow();
                }
                catch (...)
                {
                    return false;
                }
            }

            bool TryWriteDumpFileMayThrow()
            {
                SYSTEMTIME now{};
                ::GetLocalTime(&now);
                const auto stem = std::format(L"{}_{:04}{:02}{:02}_{:02}{:02}{:02}_pid{}_{}", _processName, now.wYear,
                                              now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond,
                                              ::GetCurrentProcessId(), std::wstring_view{_reasonChars.data()});
                // 같은 초·같은 이유여도 덮어쓰지 않는다(연달아 뜬 덤프를 비교하는 일이 있다)
                HANDLE file = INVALID_HANDLE_VALUE;
                for (int32_t n = 1; n <= kMaxSameNameDumps && file == INVALID_HANDLE_VALUE; ++n)
                {
                    _path = _directory / (n == 1 ? stem + L".dmp" : std::format(L"{}_{}.dmp", stem, n));
                    file = ::CreateFileW(_path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL,
                                         nullptr);
                    if (file == INVALID_HANDLE_VALUE && ::GetLastError() != ERROR_FILE_EXISTS)
                    {
                        break;
                    }
                }
                if (file == INVALID_HANDLE_VALUE)
                {
                    return false;
                }
                const auto type = _kind == EDumpKind::Mini ? kMiniFlags : kFullFlags;
                bool isWritten = false;
                if (_method == EDumpMethod::Snapshot)
                {
                    isWritten = TryWriteFromSnapshot(file, type);
                }
                else
                {
                    MINIDUMP_EXCEPTION_INFORMATION info{_threadId, _exception, FALSE};
                    isWritten = ::MiniDumpWriteDump(::GetCurrentProcess(), ::GetCurrentProcessId(), file, type,
                                             _exception != nullptr ? &info : nullptr, nullptr, nullptr) != FALSE;
                }
                ::CloseHandle(file);
                return isWritten;
            }

            static bool TryWriteFromSnapshot(const HANDLE file, const MINIDUMP_TYPE type)
            {
                constexpr auto kCaptureFlags =
                    PSS_CAPTURE_VA_CLONE | PSS_CAPTURE_HANDLES | PSS_CAPTURE_HANDLE_NAME_INFORMATION |
                    PSS_CAPTURE_HANDLE_BASIC_INFORMATION | PSS_CAPTURE_HANDLE_TYPE_SPECIFIC_INFORMATION |
                    PSS_CAPTURE_HANDLE_TRACE | PSS_CAPTURE_THREADS | PSS_CAPTURE_THREAD_CONTEXT |
                    PSS_CAPTURE_THREAD_CONTEXT_EXTENDED | PSS_CREATE_BREAKAWAY | PSS_CREATE_BREAKAWAY_OPTIONAL |
                    PSS_CREATE_USE_VM_ALLOCATIONS | PSS_CREATE_RELEASE_SECTION;
                HPSS snapshot{};
                if (::PssCaptureSnapshot(::GetCurrentProcess(), kCaptureFlags, CONTEXT_ALL, &snapshot) != ERROR_SUCCESS)
                {
                    return false;
                }
                // MiniDumpWriteDump 에 "이 핸들은 프로세스가 아니라 스냅샷"이라고 알리는 콜백
                MINIDUMP_CALLBACK_INFORMATION callback{
                    [](PVOID, const PMINIDUMP_CALLBACK_INPUT input, const PMINIDUMP_CALLBACK_OUTPUT output) -> BOOL
                    {
                        if (input->CallbackType == IsProcessSnapshotCallback)
                        {
                            output->Status = S_FALSE;
                        }
                        return TRUE;
                    },
                    nullptr};
                const auto isWritten = ::MiniDumpWriteDump(static_cast<HANDLE>(snapshot), ::GetCurrentProcessId(),
                                                           file, type, nullptr, nullptr, &callback) != FALSE;
                static_cast<void>(::PssFreeSnapshot(::GetCurrentProcess(), snapshot));
                return isWritten;
            }

            std::filesystem::path _directory;
            EDumpKind _crashKind;
            void (*_afterCrash)();
            // ms
            DWORD _afterCrashTimeout;
            std::wstring _processName;
            HANDLE _request;
            HANDLE _done;
            HANDLE _afterCrashDone;
            std::atomic<DWORD> _dumpThreadId{};
            std::mutex _mutex;
            // 요청 칸: _mutex 를 잡은 쪽이 채우고 덤프 스레드가 읽는다
            EDumpKind _kind{};
            EDumpMethod _method{};
            EXCEPTION_POINTERS* _exception{};
            DWORD _threadId{};
            std::array<wchar_t, kReasonChars> _reasonChars{};
            // 결과 칸(덤프 스레드가 채우고, 요청한 쪽이 읽는다)
            std::filesystem::path _path;
            bool _isWritten{};
        };

        std::atomic<Dumper*> s_dumper{};

        // 예외를 처리기 밖으로 내보내지 않는다: 덤프는 못 남겨도 프로세스는 원래 종료 코드로 끝나야 한다.
        void WriteCrashDump(Dumper& dumper, const std::string_view reason, EXCEPTION_POINTERS* const exception) noexcept
        {
            if (dumper.IsDumpThread())
            {
                static_cast<void>(std::fputs("CrashDump: dump thread crashed, no dump\n", stderr));
                return;
            }
            try
            {
                static_cast<void>(dumper.Write(dumper.CrashKind(), reason, exception));
            }
            catch (...)
            {
                static_cast<void>(std::fputs("CrashDump: failed to write dump\n", stderr));
            }
        }

        // 처리기는 모두 noexcept: C 함수(SetUnhandledExceptionFilter 등)에 넘기므로 예외가 나가면 안 된다.
        [[noreturn]] void DumpAndExit(const std::string_view reason, const DWORD code) noexcept
        {
            CONTEXT context{};
            ::RtlCaptureContext(&context);
            EXCEPTION_RECORD record{};
            record.ExceptionCode = code;
            record.ExceptionAddress = _ReturnAddress();
            EXCEPTION_POINTERS pointers{&record, &context};
            if (auto* const dumper = s_dumper.load(std::memory_order_acquire))
            {
                WriteCrashDump(*dumper, reason, &pointers);
            }
            ::TerminateProcess(::GetCurrentProcess(), code);
            // TerminateProcess 는 돌아오지 않는다
            __fastfail(FAST_FAIL_FATAL_APP_EXIT);
        }

        LONG WINAPI OnUnhandledException(EXCEPTION_POINTERS* const exception) noexcept
        {
            if (auto* const dumper = s_dumper.load(std::memory_order_acquire))
            {
                WriteCrashDump(*dumper, "crash", exception);
            }
            // 프로세스를 끝낸다(종료 코드 = 예외 코드)
            return EXCEPTION_EXECUTE_HANDLER;
        }

        void OnTerminate() noexcept
        {
            DumpAndExit("terminate", kTerminateCode);
        }

        // terminate 처리기는 MSVC 에서 스레드마다 따로라 Install 한 스레드만 덮는다. 다른 스레드의 terminate 는
        // abort 를 부르고 SIGABRT 처리기는 프로세스 전체라 여기서 잡는다(코드 안의 std::abort() 도).
        void OnAbortSignal(int32_t) noexcept
        {
            DumpAndExit("abort", kAbortCode);
        }

        void OnPureCall() noexcept
        {
            DumpAndExit("purecall", kPureCallCode);
        }

        void OnInvalidParameter(const wchar_t*, const wchar_t*, const wchar_t*, uint32_t, uintptr_t) noexcept
        {
            DumpAndExit("invalidparameter", kInvalidParameterCode);
        }
    }

    void CrashDump::Install(const CrashDumpOptions& options)
    {
        if (s_dumper.load(std::memory_order_acquire) != nullptr)
        {
            throw CoreException(ECoreErrorCode::InvalidArgument, "CrashDump::Install 을 두 번 불렀다");
        }
        // 지우지 않는다(위 Dumper 소멸자)
        s_dumper.store(new Dumper(options), std::memory_order_release);

        // 오류 보고·abort 메시지 창을 띄우지 않는다(서버는 창을 기다리면 안 된다)
        ::SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
        static_cast<void>(_set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT));

        ::SetUnhandledExceptionFilter(OnUnhandledException);
        static_cast<void>(std::set_terminate(OnTerminate));
        static_cast<void>(std::signal(SIGABRT, OnAbortSignal));
        static_cast<void>(_set_purecall_handler(OnPureCall));
        static_cast<void>(_set_invalid_parameter_handler(OnInvalidParameter));
    }

    bool CrashDump::IsInstalled() noexcept
    {
        return s_dumper.load(std::memory_order_acquire) != nullptr;
    }

    std::filesystem::path CrashDump::Write(const EDumpKind kind, const std::string_view reason,
                                           const EDumpMethod method)
    {
        auto* const dumper = s_dumper.load(std::memory_order_acquire);
        if (dumper == nullptr)
        {
            throw CoreException(ECoreErrorCode::InvalidArgument, "CrashDump::Write 를 Install 전에 불렀다");
        }
        return dumper->Write(kind, reason, nullptr, method);
    }
}
