#pragma once

namespace Core
{
    // IOCP 로 돌아오는 비동기 작업 하나. OVERLAPPED* 를 되돌릴 때 static_cast 를 쓴다:
    // 가상 함수 때문에 OVERLAPPED 가 맨 앞이 아닐 수 있어 reinterpret_cast 는 틀린다.
    // 수명: 커널이 OVERLAPPED 를 든 동안(건 뒤 완료까지) 살아 있어야 한다(세션 작업은 keepAlive, Post 는 힙).
    struct IoOperation : OVERLAPPED
    {
        IoOperation() : OVERLAPPED{} {}
        virtual ~IoOperation() = default;

        IoOperation(const IoOperation&) = delete;
        IoOperation& operator=(const IoOperation&) = delete;

        // 작업을 다시 걸기 전에 부른다(커널이 쓰던 필드를 비운다).
        void ResetOverlapped() noexcept { static_cast<OVERLAPPED&>(*this) = OVERLAPPED{}; }

        // 완료가 온 I/O 스레드에서 불린다. error 는 0 또는 GetLastError 값.
        virtual void Complete(DWORD bytesTransferred, DWORD error) = 0;

        // 워커가 멈춘 뒤 남은 완료를 버릴 때. 붙잡은 것을 놓기만 한다.
        virtual void Discard() = 0;
    };
}
