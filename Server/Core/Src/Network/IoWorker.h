#pragma once

namespace Core
{
    // **완료 포트 하나 + 그 포트를 도는 스레드 하나.**
    //
    // 세션은 만들어질 때 워커 하나에 묶이고(소켓을 이 포트에 연결한다), 그 세션의 수신 완료 · 송신
    // 완료 · 종료가 **전부 이 스레드에서만** 돈다. 그래서 세션 내부 상태(보내는 중인 버퍼, 소켓 핸들)에
    // 락이 없다. 다른 스레드(레인)가 세션을 만져야 하면 Post() 로 이 스레드에 넘긴다. 예외는 송신 적재
    // 하나다: 다른 스레드가 짧은 잠금 안에서 세션의 적재 버퍼에 붙이고, Post 는 묶음마다 한 번만 한다
    // (프레임마다 Post 하면 Post 비용이 송신을 못 따라간다, Session 주석).
    //
    // **왜 포트 하나에 스레드 N개가 아니라 포트 N개에 스레드 하나씩인가**: 흔한 IOCP 구성은 포트
    // 하나를 여러 스레드가 함께 돌지만, 그러면 한 세션의 수신 완료와 송신 완료가 서로 다른 스레드에서
    // 동시에 돌 수 있어 세션마다 락이 필요하다. 이 저장소는 레인과 같은 원칙(주인이 같으면 스레드가
    // 같다)을 소켓 단계에도 적용했다. 대가는 편중이다 -- 한 워커의 세션만 바쁘면 다른 워커가 돕지 못한다.
    class IoWorker
    {
    public:
        explicit IoWorker(const size_t index);
        ~IoWorker();

        IoWorker(const IoWorker&) = delete;
        IoWorker& operator=(const IoWorker&) = delete;

        void Start();

        // 스레드에 멈추라고 알린다. 이미 포트에 들어 있는 완료 중 일부는 처리되지 않을 수 있다.
        void Stop();
        void Join();

        // 소켓을 이 포트에 연결한다. **소켓 하나는 포트 하나에만** 연결할 수 있다. 실패하면 예외.
        void Associate(SOCKET socket);

        // task 를 이 워커 스레드에서 돌린다. 어느 스레드에서 불러도 된다. 멈춘 뒤에 넣은 일은 버려진다.
        void Post(std::function<void()> task);

        [[nodiscard]] size_t Index() const noexcept { return _index; }

    private:
        void Run();

        // 멈춤 신호. 완료 키로 보내고 OVERLAPPED 는 비운다(소켓 완료는 키가 늘 0 이라 겹치지 않는다).
        static constexpr ULONG_PTR kStopKey = 1;

        const size_t _index;
        HANDLE _port{nullptr};
        std::thread _thread;
    };
}
