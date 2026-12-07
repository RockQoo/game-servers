#include "pch.h"
#include "Server/Core/Src/Metrics/ProcessSampler.h"

#include <winternl.h>

namespace Core
{
    namespace
    {
        // SystemProcessInformation 의 프로세스 항목 바로 뒤에 NumberOfThreads 개가 붙는 스레드 항목. winternl.h 는 프로세스 항목만
        // 공개하므로(필드 이름 일부는 Reserved) 스레드 항목은 여기서 적는다. x64 배치이고 크기를 static_assert 로 고정한다.
        struct SystemThreadInformation
        {
            LARGE_INTEGER kernelTime;
            LARGE_INTEGER userTime;
            LARGE_INTEGER createTime;
            ULONG waitTime;
            PVOID startAddress;
            HANDLE uniqueProcess;   // CLIENT_ID
            HANDLE uniqueThread;
            LONG priority;
            LONG basePriority;
            ULONG contextSwitches;
            ULONG threadState;
            ULONG waitReason;
        };
        static_assert(sizeof(SystemThreadInformation) == 0x50, "SYSTEM_THREAD_INFORMATION 은 x64 에서 0x50 바이트다");
        static_assert(sizeof(SYSTEM_PROCESS_INFORMATION) == 0x100, "SYSTEM_PROCESS_INFORMATION 은 x64 에서 0x100 바이트다");

        using NtQuerySystemInformationFn = LONG(NTAPI*)(ULONG, PVOID, ULONG, PULONG);

        [[nodiscard]] NtQuerySystemInformationFn LoadQuery() noexcept
        {
            // ntdll 은 모든 프로세스에 이미 올라와 있다. 링크 의존을 늘리지 않으려고 주소만 찾는다.
            const HMODULE ntdll = ::GetModuleHandleW(L"ntdll.dll");
            if (ntdll == nullptr)
            {
                return nullptr;
            }
            return reinterpret_cast<NtQuerySystemInformationFn>(::GetProcAddress(ntdll, "NtQuerySystemInformation"));
        }

        [[nodiscard]] int64_t ToInt64(const FILETIME& time) noexcept
        {
            return static_cast<int64_t>((static_cast<uint64_t>(time.dwHighDateTime) << 32) | time.dwLowDateTime);
        }

        [[nodiscard]] std::string ReadThreadName(const uint32_t threadId)
        {
            const HANDLE thread = ::OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, threadId);
            if (thread == nullptr)
            {
                return {};
            }

            std::string name;
            PWSTR wide = nullptr;
            if (SUCCEEDED(::GetThreadDescription(thread, &wide)) && wide != nullptr)
            {
                const int bytes = ::WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);
                if (bytes > 1)
                {
                    name.resize(static_cast<size_t>(bytes - 1));
                    ::WideCharToMultiByte(CP_UTF8, 0, wide, -1, name.data(), bytes, nullptr, nullptr);
                }
                ::LocalFree(wide);
            }
            ::CloseHandle(thread);
            return name;
        }
    }

    ProcessSample ProcessSampler::Sample()
    {
        ProcessSample sample;
        sample.at = std::chrono::steady_clock::now();

        FILETIME created{};
        FILETIME exited{};
        FILETIME kernel{};
        FILETIME user{};
        if (::GetProcessTimes(::GetCurrentProcess(), &created, &exited, &kernel, &user))
        {
            sample.processCpu100ns = ToInt64(kernel) + ToInt64(user);
        }

        static const auto s_query = LoadQuery();
        if (s_query == nullptr)
        {
            return sample;
        }

        constexpr ULONG kSystemProcessInformation = 5;
        constexpr LONG kInfoLengthMismatch = static_cast<LONG>(0xC0000004L);
        if (_buffer.empty())
        {
            _buffer.resize(512 * 1024);
        }
        for (int attempt = 0; attempt < 4; ++attempt)
        {
            ULONG needed = 0;
            const LONG status = s_query(kSystemProcessInformation, _buffer.data(), static_cast<ULONG>(_buffer.size()), &needed);
            if (status == kInfoLengthMismatch)
            {
                // 그사이 프로세스가 늘 수 있어 여유를 둔다.
                _buffer.resize(std::max<size_t>(needed, _buffer.size()) + 64 * 1024);
                continue;
            }
            if (status < 0)
            {
                return sample;
            }

            const auto selfId = static_cast<uintptr_t>(::GetCurrentProcessId());
            // 스레드 생성 시각(시스템 시각, 100ns)과 견줄 지금 시각 -- 빈 이름을 확정할지 고른다.
            FILETIME nowTime{};
            ::GetSystemTimeAsFileTime(&nowTime);
            const int64_t now100ns = ToInt64(nowTime);
            constexpr int64_t kSettle100ns = std::chrono::duration_cast<std::chrono::nanoseconds>(kNameSettleTime).count() / 100;
            size_t offset = 0;
            for (;;)
            {
                const auto* const process = reinterpret_cast<const SYSTEM_PROCESS_INFORMATION*>(_buffer.data() + offset);
                if (reinterpret_cast<uintptr_t>(process->UniqueProcessId) == selfId)
                {
                    sample.privateBytes = static_cast<uint64_t>(process->PrivatePageCount);
                    const auto* const threads = reinterpret_cast<const SystemThreadInformation*>(process + 1);
                    sample.threads.reserve(process->NumberOfThreads);
                    std::unordered_map<ThreadKey, std::string, ThreadKeyHash> seen;
                    seen.reserve(process->NumberOfThreads);
                    for (ULONG index = 0; index < process->NumberOfThreads; ++index)
                    {
                        const auto& thread = threads[index];
                        const ThreadKey key{
                            .threadId = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(thread.uniqueThread)),
                            .createTime100ns = thread.createTime.QuadPart,
                        };
                        std::string name;
                        if (const auto cached = _names.find(key); cached != _names.end())
                        {
                            name = cached->second;
                            seen.emplace(key, name);
                        }
                        else
                        {
                            name = ReadThreadName(key.threadId);
                            ++_nameReads;
                            if (!name.empty() || now100ns - key.createTime100ns >= kSettle100ns)
                            {
                                seen.emplace(key, name);
                            }
                        }
                        sample.threads.push_back(ThreadSample{
                            .threadId = key.threadId,
                            .createTime100ns = key.createTime100ns,
                            .name = std::move(name),
                            .cpu100ns = thread.kernelTime.QuadPart + thread.userTime.QuadPart,
                            .contextSwitches = thread.contextSwitches,
                        });
                    }
                    _names = std::move(seen);   // 이번 표본에 있는 스레드만 남긴다
                    return sample;
                }
                if (process->NextEntryOffset == 0)
                {
                    return sample;
                }
                offset += process->NextEntryOffset;
            }
        }
        return sample;
    }

    ProcessDelta ProcessSampler::Diff(const ProcessSample& prev, const ProcessSample& now)
    {
        ProcessDelta delta;
        delta.seconds = std::chrono::duration<double>(now.at - prev.at).count();
        delta.privateBytes = now.privateBytes;
        const double interval100ns = std::max(delta.seconds, 1e-9) * 1e7;
        const auto pct = [interval100ns](const int64_t cpu100ns)
        {
            return static_cast<double>(std::max<int64_t>(cpu100ns, 0)) * 100.0 / interval100ns;
        };
        delta.cpuPct = pct(now.processCpu100ns - prev.processCpu100ns);

        // 스레드 목록이 빈 표본 = OS 표본 실패(살아 있는 프로세스에는 이 함수를 부르는 스레드가 늘 있다). 그 표본을 낀 차이는 스레드 값을
        // 내지 않는다 -- 앞 표본이 비었는데 짝을 지으면 모든 스레드가 '새 스레드'가 되어 평생 누적이 한 회차 몫으로 튄다(12-07 3차 리뷰
        // C1-01). 실패 다음 회차는 스레드 쪽의 기준점만 되고 그다음 회차부터 다시 나온다. 프로세스 CPU 는 GetProcessTimes 라 그대로 낸다.
        if (prev.threads.empty() || now.threads.empty())
        {
            return delta;
        }

        // (id, 생성 시각)이 같아야 같은 스레드다. id 가 같고 생성 시각이 다르면 끝난 스레드의 id 를 받은 새 스레드다(누적 그대로 = 새 스레드 몫).
        std::unordered_map<uint32_t, const ThreadSample*> before;
        before.reserve(prev.threads.size());
        for (const auto& thread : prev.threads)
        {
            before.emplace(thread.threadId, &thread);
        }

        delta.threads.reserve(now.threads.size());
        for (const auto& thread : now.threads)
        {
            int64_t cpu = thread.cpu100ns;
            uint64_t switches = thread.contextSwitches;
            if (const auto found = before.find(thread.threadId);
                found != before.end() && found->second->createTime100ns == thread.createTime100ns)
            {
                cpu -= found->second->cpu100ns;
                // 같은 스레드의 32비트 계수기(ULONG)가 한 바퀴 돌았으면 돈 만큼으로 본다(스레드 평생 누적이 약 43억을 넘을 때).
                switches = thread.contextSwitches >= found->second->contextSwitches
                    ? thread.contextSwitches - found->second->contextSwitches
                    : thread.contextSwitches + (uint64_t{1} << 32) - found->second->contextSwitches;
            }
            delta.contextSwitches += switches;
            delta.threads.push_back(ThreadDelta{.threadId = thread.threadId, .name = thread.name, .cpuPct = pct(cpu), .contextSwitches = switches});
        }
        std::ranges::stable_sort(delta.threads, std::ranges::greater{}, &ThreadDelta::cpuPct);
        return delta;
    }
}
