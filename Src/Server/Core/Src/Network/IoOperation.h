#pragma once

namespace Core
{
    // 완료 포트(IOCP)로 돌아오는 비동기 작업 하나. **OVERLAPPED 를 기반 클래스로 둔다** --
    // GetQueuedCompletionStatus 가 돌려준 OVERLAPPED* 를 static_cast 로 이 타입으로 되돌린다.
    // (가상 함수가 있어 OVERLAPPED 가 객체 맨 앞에 오지 않을 수 있다. 그래서 reinterpret_cast 가
    // 아니라 오프셋을 맞춰 주는 static_cast 를 쓴다.)
    //
    // **수명 규칙**: 커널이 이 OVERLAPPED 를 들고 있는 동안(작업을 건 뒤 완료가 올 때까지) 객체가
    // 살아 있어야 한다. 세션의 수신/송신 작업은 세션 멤버로 두고 작업을 걸 때 세션의 shared_ptr 을
    // 붙잡아 둔다(SessionOperation). 일회성 작업(IoWorker::Post)은 힙에 만들고 완료 때 지운다.
    struct IoOperation : OVERLAPPED
    {
        IoOperation() : OVERLAPPED{} {}
        virtual ~IoOperation() = default;

        IoOperation(const IoOperation&) = delete;
        IoOperation& operator=(const IoOperation&) = delete;

        // 작업을 다시 걸기 전에 부른다. 커널이 쓰던 필드(Internal, Offset 등)를 비운다.
        void ResetOverlapped() noexcept { static_cast<OVERLAPPED&>(*this) = OVERLAPPED{}; }

        // **완료가 온 I/O 스레드에서** 불린다. error 는 0(성공) 또는 GetLastError 값이다.
        virtual void Complete(DWORD bytesTransferred, DWORD error) = 0;

        // 워커가 멈춘 뒤 포트에 남아 있던 완료를 버릴 때 불린다. 붙잡고 있던 것을 놓기만 한다.
        virtual void Discard() = 0;
    };
}
