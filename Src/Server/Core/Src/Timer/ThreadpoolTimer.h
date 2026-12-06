#pragma once

namespace Core
{
    // 한 번 울리는 타이머. 울린 뒤 다시 걸 수 있다. **고해상도 대기 타이머 + 스레드풀 대기**로 만든다.
    //
    // **왜 스레드풀 타이머(CreateThreadpoolTimer)가 아닌가**: 그쪽은 시스템 타이머 해상도(기본 약 15.6ms)에
    // 묶여 있어서, 존의 팬아웃 플러시 10ms 주기(intervals.fanout_flush_ms)를 걸면 매 회차가 15ms 남짓으로 늘어나 계속 밀린다
    // (실제로 겪었다). 존 틱 50ms 도 같은 타이머(RepeatingTimer)로 건다.
    // CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 대기 타이머는 1ms 안쪽으로 깨어나고, 프로세스 전체의
    // 타이머 해상도(timeBeginPeriod)를 건드리지 않는다.
    //
    // 콜백은 스레드풀 스레드에서 돈다(I/O 스레드도 레인 스레드도 아니다). 그래서 콜백은 짧게
    // 끝내고 실제 일은 레인으로 넘긴다(PushMsg) -- 이 저장소의 타이머 콜백이 전부 그렇다.
    //
    // **같은 타이머의 콜백은 겹치지 않는다.** 한 번 울리는 타이머라, 다음 만기는 콜백 안에서
    // 다시 걸어야 생기기 때문이다(RepeatingTimer 가 그렇게 쓴다).
    //
    // **Cancel()은 콜백 안에서 부르면 안 된다.** 돌고 있는 콜백이 끝날 때까지 기다리므로 자기 자신을
    // 기다리며 멈춘다. 소멸자도 Cancel()을 부르므로 같은 규칙이다.
    class ThreadpoolTimer
    {
    public:
        using Callback = std::function<void()>;

        explicit ThreadpoolTimer(Callback onExpire);
        ~ThreadpoolTimer();

        ThreadpoolTimer(const ThreadpoolTimer&) = delete;
        ThreadpoolTimer& operator=(const ThreadpoolTimer&) = delete;

        // 지금부터 delay 뒤에 한 번 울린다. 이미 걸려 있으면 새 시각으로 바꾼다. 0 이하면 곧바로 울린다.
        void ArmAfter(std::chrono::nanoseconds delay);

        // 걸려 있는 만기를 지우고, **이미 돌고 있는 콜백이 끝날 때까지 기다린다.** 돌아오면 이 호출
        // 전에 걸린 만기로는 콜백이 더 돌지 않는다. 단, 그 사이 콜백이 스스로 다시 걸었다면 그 만기는
        // 남는다 -- 다시 거는 쪽이 멈춤 표시를 먼저 봐야 한다(RepeatingTimer::Stop 참고).
        void Cancel();

    private:
        static void CALLBACK OnSignaled(PTP_CALLBACK_INSTANCE instance, PVOID context, PTP_WAIT wait,
                                        TP_WAIT_RESULT result);

        Callback _onExpire;
        HANDLE _timer{nullptr};
        PTP_WAIT _wait{nullptr};
    };
}
