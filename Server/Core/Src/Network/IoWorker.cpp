#include "pch.h"
#include "Server/Core/Src/Network/IoWorker.h"
#include "Server/Core/Src/Network/IoOperation.h"

#include "Server/Core/Src/Base/CoreException.h"

namespace Core
{
    namespace
    {
        // Post() 로 넘긴 일 하나. 힙에 만들고, 완료나 버림 때 스스로 지운다.
        struct PostedTask final : IoOperation
        {
            explicit PostedTask(std::function<void()> work) : task(std::move(work)) {}

            void Complete(DWORD /*bytesTransferred*/, DWORD /*error*/) override
            {
                // 지우기 전에 꺼내 둔다 -- task 가 던져도 이 객체는 새지 않는다.
                const std::unique_ptr<PostedTask> owner(this);
                task();
            }

            void Discard() override { delete this; }

            std::function<void()> task;
        };
    }

    IoWorker::IoWorker(const size_t index)
        : _index(index)
    {
        // 마지막 인자 1 = 이 포트에서 동시에 도는 스레드 수. 스레드를 하나만 붙이므로 1이다.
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

        // **남은 완료를 비운다.** 세션 작업은 세션의 shared_ptr 을 붙잡고 있어서, 버리지 않으면 세션이
        // 영영 해제되지 않는다. 스레드가 끝났으므로 여기서 꺼내도 겹치는 스레드가 없다.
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
        // 완료 키는 쓰지 않는다(0). 어느 작업의 완료인지는 OVERLAPPED 가 곧 IoOperation 이라 알 수 있다.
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
                // OVERLAPPED 가 없으면 작업 완료가 아니다: 멈춤 신호거나 포트 자체의 오류다.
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

            // ok == FALSE 이면서 OVERLAPPED 가 있으면 **작업이 실패한 것**이다(연결 끊김, 취소 등).
            // 실패도 완료이므로 똑같이 그 작업에 넘긴다 -- 세션은 이것을 보고 닫는다.
            const DWORD error = ok ? 0 : ::GetLastError();

            // **핸들러 예외는 여기서 잡지 않는다.** 잡고 계속 돌면 그 세션은 수신을 다시 걸지 못한 채
            // 조용히 멈춘다. 예외를 낼 수 있는 자리(프레이밍, 패킷 조립)는 세션이 직접 잡아 연결을 닫는다.
            static_cast<IoOperation*>(overlapped)->Complete(bytes, error);
        }
    }
}
