#pragma once

#include "Server/Core/Src/Timer/ThreadpoolTimer.h"

namespace Core
{
    // 드리프트를 보정하는 고정 간격 타이머 (매번 "지금 + interval"이 아니라 다음 "절대 시각"을
    // 예약한다). 만기 감시는 고해상도 대기 타이머(ThreadpoolTimer)가 하고, 콜백은 스레드풀 스레드에서 돈다.
    // 콜백은 박자만 알리고 실제 일은 레인으로 넘긴다(TimerProcessor 가 PushMsg 로 넘긴다).
    //
    // **콜백은 겹치지 않는다.** 한 번 울리는 타이머를 콜백 끝에서 다시 걸기 때문이다. 그래서 아래
    // 멤버들(_nextTick, _bypassing)은 콜백 안에서만 만지면 락이 필요 없다.
    class RepeatingTimer
    {
    public:
        using Callback = std::function<void()>;

        RepeatingTimer();
        ~RepeatingTimer();

        RepeatingTimer(const RepeatingTimer&) = delete;
        RepeatingTimer& operator=(const RepeatingTimer&) = delete;

        void Start(const std::chrono::milliseconds interval, Callback callback);

        // 돌아오면 콜백이 더 돌지 않는다(도는 중이던 콜백은 끝날 때까지 기다린다). 콜백 안에서 부르지 않는다.
        void Stop();

        // 밀려서 건너뛴 주기의 누적 횟수. 0이 아니면 그 타이머가 붙은 레인이 주기를 못 지키고
        // 있다는 뜻이라, 틱 기반 콘텐츠(전투 등)의 이상을 그 콘텐츠 탓으로 오해하기 전에
        // 먼저 볼 값이다.
        [[nodiscard]] int64_t BypassCount() const noexcept { return _bypassCount.load(); }

        // 지금 도는 콜백이 원래 울려야 했던 박자 시각. **콜백 안에서만 부른다**(콜백이 끝나면 다음 박자로 넘어간다).
        // 콜백 안의 지금 시각에서 빼면 스레드풀이 콜백을 늦게 부른 만큼(앞 콜백이 오래 걸렸거나 OS 가 늦게 깨움)이 나온다 --
        // 존 틱의 박자 밀림(ZonePerf LagMs)은 이 시각부터 잰다(12-07 리뷰 C1-05).
        [[nodiscard]] std::chrono::steady_clock::time_point DueAt() const noexcept { return _nextTick; }

    private:
        void OnExpire();
        void ScheduleNext();

        // 이 배수만큼 늦으면 그 주기를 통째로 건너뛴다. 밀린 만큼 몰아서 쏘면 처리량이 더
        // 밀리는 악순환이 되므로, 따라잡지 않고 현재 시각으로 기준점을 리셋한다.
        static constexpr int32_t kBypassFactor = 5;

        std::chrono::milliseconds _interval{};
        std::chrono::steady_clock::time_point _nextTick{};
        Callback _callback;
        std::atomic<bool> _running{false};

        // 콜백 안에서만 읽고 쓰므로 평범한 bool이면 된다. 누적 횟수만 밖에서 읽을 수 있게 atomic.
        bool _bypassing{false};
        std::atomic<int64_t> _bypassCount{0};

        // **마지막 멤버다.** 소멸할 때 가장 먼저 사라지며 도는 콜백을 기다리므로, 콜백이 만지는 위
        // 멤버들은 그동안 살아 있다.
        ThreadpoolTimer _timer;
    };
}
