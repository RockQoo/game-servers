#pragma once

namespace Core
{
    // 완료 포트 하나 + 스레드 하나. 세션의 수신·송신 완료·종료가 전부 묶인 워커 스레드에서만 돌아 세션 상태에 락이 없다
    // (예외: 송신 적재 버퍼만 짧은 잠금). 다른 스레드는 Post() 로 넘긴다.
    // 포트 하나에 스레드 N개가 아닌 이유: 한 세션의 완료가 여러 스레드에서 동시에 돌아 세션마다 락이 필요해진다.
    // 대가는 편중이다(한 워커의 세션만 바쁘면 다른 워커가 돕지 못한다).
    class IoWorker
    {
    public:
        using UPtr = std::unique_ptr<IoWorker>;

        explicit IoWorker(const size_t index);
        ~IoWorker();

        IoWorker(const IoWorker&) = delete;
        IoWorker& operator=(const IoWorker&) = delete;

        void Start();

        // 이미 포트에 들어 있는 완료 중 일부는 처리되지 않을 수 있다.
        void Stop();
        void Join();

        // 소켓 하나는 포트 하나에만 연결할 수 있다. 실패하면 예외.
        void Associate(SOCKET socket);

        // 어느 스레드에서든 부를 수 있다. 멈춘 뒤에 넣은 일은 버려진다.
        void Post(std::function<void()> task);

        [[nodiscard]] size_t Index() const noexcept { return _index; }

    private:
        void Run();

        // 소켓 완료는 키가 늘 0 이라 겹치지 않는다.
        static constexpr ULONG_PTR kStopKey = 1;

        const size_t _index;
        HANDLE _port{nullptr};
        std::thread _thread;
    };
}
