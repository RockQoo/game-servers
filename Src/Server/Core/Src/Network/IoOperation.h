#pragma once

namespace Core
{
    // IOCP 로 돌아오는 비동기 작업 하나. OVERLAPPED* 를 되돌릴 때 static_cast 를 쓴다:
    // 가상 함수 때문에 OVERLAPPED 가 맨 앞이 아닐 수 있어 reinterpret_cast 는 틀린다.
    // 수명: 커널이 OVERLAPPED 를 든 동안(건 뒤 완료까지) 살아 있어야 한다(세션 작업은 keepAlive, Post 는 힙).
    struct IoOperationBase : OVERLAPPED
    {
        IoOperationBase() : OVERLAPPED{} {}
        virtual ~IoOperationBase() = default;

        IoOperationBase(const IoOperationBase&) = delete;
        IoOperationBase& operator=(const IoOperationBase&) = delete;

        // 작업을 다시 걸기 전에 부른다(커널이 쓰던 필드를 비운다).
        void ResetOverlapped() noexcept { static_cast<OVERLAPPED&>(*this) = OVERLAPPED{}; }

        // 완료가 온 I/O 스레드에서 불린다. error 는 0 또는 GetLastError 값.
        virtual void Complete(DWORD bytesTransferred, DWORD error) = 0;

        // 워커가 멈춘 뒤 남은 완료를 버릴 때. 붙잡은 것을 놓기만 한다.
        virtual void Discard() = 0;
    };

    // 주인(세션·Listener·Connector)의 작업. 걸 때 keepAlive 에 주인을 넣어, 커널이 OVERLAPPED 를 든 동안 주인이 해제되지 않게 한다.
    // Discard 는 주인마다 놓을 것이 달라 파생이 정한다.
    template <typename TOwner>
    struct OwnerOperation : IoOperationBase
    {
        using Handler = void (TOwner::*)(DWORD bytesTransferred, DWORD error);

        OwnerOperation(TOwner& ownerRef, const Handler onComplete) : owner(ownerRef), handler(onComplete) {}

        // 매개변수에 const 를 붙이지 않는다: 템플릿에서 붙이면 MSVC 가 C4373(재정의 시 const 차이)을 낸다.
        void Complete(DWORD bytesTransferred, DWORD error) final
        {
            // 먼저 꺼낸다: 핸들러가 같은 작업을 다시 걸면 keepAlive 가 다시 채워지고, 그동안 이 지역 변수가 주인을 살려 둔다.
            const std::shared_ptr<TOwner> self = std::move(keepAlive);
            (owner.*handler)(bytesTransferred, error);
        }

        TOwner& owner;
        const Handler handler;
        std::shared_ptr<TOwner> keepAlive;
    };
}
