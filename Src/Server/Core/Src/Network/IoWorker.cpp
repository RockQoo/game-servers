#include "pch.h"
#include "Server/Core/Src/Network/IoWorker.h"
#include "Server/Core/Src/Network/IoOperation.h"

#include "Server/Core/Src/Base/CoreException.h"

namespace Core
{
    namespace
    {
        struct PostedTask final : IoOperation
        {
            using UPtr = std::unique_ptr<PostedTask>;

            explicit PostedTask(std::function<void()> work) : task(std::move(work)) {}

            void Complete(DWORD /*bytesTransferred*/, DWORD /*error*/) override
            {
                // task 가 던져도 이 객체가 새지 않게 먼저 소유를 잡는다.
                const UPtr owner(this);
                task();
            }

            void Discard() override { delete this; }

            std::function<void()> task;
        };
    }

    IoWorker::IoWorker(const size_t index)
        : _index(index)
    {
        // 마지막 인자 1 = 동시 스레드 수(스레드 하나만 붙인다).
        _port = ::CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 1);
        if (_port == nullptr)
        {
            throw CoreException(ECoreErrorCode::SystemError,
                                      "CreateIoCompletionPort 실패: " + std::to_string(::GetLastError()));
        }
    }

    IoWorker::~IoWorker()
    {
        Stop();
        Join();

        // 남은 완료를 버린다: 세션 작업이 shared_ptr 을 붙잡고 있어 안 버리면 세션이 영영 해제되지 않는다.
        DWORD bytes = 0;
        ULONG_PTR key = 0;
        OVERLAPPED* overlapped = nullptr;
        while (::GetQueuedCompletionStatus(_port, &bytes, &key, &overlapped, 0) || overlapped != nullptr)
        {
            if (overlapped != nullptr)
            {
                static_cast<IoOperation*>(overlapped)->Discard();
            }
            overlapped = nullptr;
        }

        ::CloseHandle(_port);
    }

    void IoWorker::Start()
    {
        _thread = std::thread([this]
        {
            const auto name = L"Io#" + std::to_wstring(_index);
            ::SetThreadDescription(::GetCurrentThread(), name.c_str());
            Run();
        });
    }

    void IoWorker::Stop()
    {
        if (_thread.joinable())
        {
            ::PostQueuedCompletionStatus(_port, 0, kStopKey, nullptr);
        }
    }

    void IoWorker::Join()
    {
        if (_thread.joinable())
        {
            _thread.join();
        }
    }

    void IoWorker::Associate(const SOCKET socket)
    {
        // 완료 키는 0: 키 1 은 kStopKey 다. 작업은 OVERLAPPED(= IoOperation)로 가린다.
        if (::CreateIoCompletionPort(reinterpret_cast<HANDLE>(socket), _port, 0, 0) == nullptr)
        {
            throw CoreException(ECoreErrorCode::SystemError,
                                      "소켓을 완료 포트에 연결하지 못했다: " + std::to_string(::GetLastError()));
        }
    }

    void IoWorker::Post(std::function<void()> task)
    {
        auto* const operation = new PostedTask(std::move(task));
        if (!::PostQueuedCompletionStatus(_port, 0, 0, operation))
        {
            delete operation;
            LOG.Error(ELogCategory::Network, "완료 포트에 일을 넣지 못했다")
                .KV("Worker", _index).KV("Error", ::GetLastError());
        }
    }

    void IoWorker::Run()
    {
        for (;;)
        {
            DWORD bytes = 0;
            ULONG_PTR key = 0;
            OVERLAPPED* overlapped = nullptr;
            const BOOL ok = ::GetQueuedCompletionStatus(_port, &bytes, &key, &overlapped, INFINITE);

            if (overlapped == nullptr)
            {
                if (key == kStopKey)
                {
                    return;
                }
                if (!ok)
                {
                    LOG.Error(ELogCategory::Network, "GetQueuedCompletionStatus 실패, I/O 스레드를 끝낸다")
                        .KV("Worker", _index).KV("Error", ::GetLastError());
                    return;
                }
                continue;
            }

            // ok == FALSE + OVERLAPPED 있음 = 작업 실패(끊김·취소). 실패도 그 작업에 넘겨 세션이 닫게 한다.
            const DWORD error = ok ? 0 : ::GetLastError();

            // 핸들러 예외를 잡지 않는다: 잡고 계속 돌면 그 세션은 수신을 다시 걸지 못한 채 조용히 멈춘다.
            // 예외가 날 자리(프레이밍·패킷 조립)는 세션이 직접 잡아 닫는다.
            static_cast<IoOperation*>(overlapped)->Complete(bytes, error);
        }
    }
}
