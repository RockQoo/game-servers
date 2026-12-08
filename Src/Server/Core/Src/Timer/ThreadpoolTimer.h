#pragma once

namespace Core
{
    // 한 번 울리는 고해상도 대기 타이머 + 스레드풀 대기. CreateThreadpoolTimer 는 시스템 해상도(약 15.6ms)에 묶여
    // 10ms 주기가 매번 15ms 남짓으로 밀렸다. 이 방식은 1ms 안쪽으로 깨어나고 timeBeginPeriod 를 건드리지 않는다.
    // 콜백은 스레드풀 스레드에서 도니 짧게 끝내고 일은 레인으로 넘긴다.
    // 함정: Cancel()(소멸자 포함)을 콜백 안에서 부르면 자기 자신을 기다리며 멈춘다.
    class ThreadpoolTimer
    {
    public:
        using Callback = std::function<void()>;

        explicit ThreadpoolTimer(Callback onExpire);
        ~ThreadpoolTimer();

        ThreadpoolTimer(const ThreadpoolTimer&) = delete;
        ThreadpoolTimer& operator=(const ThreadpoolTimer&) = delete;

        // 이미 걸려 있으면 새 시각으로 바꾼다. 0 이하면 곧바로 울린다.
        void ArmAfter(std::chrono::nanoseconds delay);

        // 도는 콜백이 끝날 때까지 기다린다. 함정: 그 사이 콜백이 스스로 다시 건 만기는 남는다 --
        // 다시 거는 쪽이 멈춤 표시를 먼저 봐야 한다(RepeatingTimer::Stop).
        void Cancel();

    private:
        static void CALLBACK OnSignaled(PTP_CALLBACK_INSTANCE instance, PVOID context, PTP_WAIT wait,
                                        TP_WAIT_RESULT result);

        Callback _onExpire;
        HANDLE _timer{nullptr};
        PTP_WAIT _wait{nullptr};
    };
}
