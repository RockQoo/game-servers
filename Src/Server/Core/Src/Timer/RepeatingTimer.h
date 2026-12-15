#pragma once

#include "Server/Core/Src/Timer/ThreadpoolTimer.h"

namespace Core
{
    // 드리프트 없게 다음 "절대 시각"을 예약한다. 콜백은 스레드풀 스레드에서 도니 박자만 알리고 일은 레인으로 넘긴다.
    // 콜백은 겹치지 않는다(한 번 울리는 타이머를 콜백 끝에서 다시 건다) -- 그래서 _nextTick·_isBypassing 은 잠금이 없다.
    class RepeatingTimer
    {
    public:
        using UPtr = std::unique_ptr<RepeatingTimer>;
        using Callback = std::function<void()>;

        RepeatingTimer();
        ~RepeatingTimer();

        RepeatingTimer(const RepeatingTimer&) = delete;
        RepeatingTimer& operator=(const RepeatingTimer&) = delete;

        void Start(const std::chrono::milliseconds interval, Callback callback);

        // 돌아오면 콜백이 더 돌지 않는다(도는 중이던 콜백은 끝날 때까지 기다린다). 콜백 안에서 부르지 않는다.
        void Stop();

        // 0 이 아니면 레인이 주기를 못 지키는 것이라 틱 콘텐츠(전투 등) 이상을 콘텐츠 탓으로 보기 전에 먼저 본다.
        [[nodiscard]] int64_t BypassCount() const noexcept { return _bypassCount.load(); }

        // 콜백 안에서만 부른다(끝나면 다음 박자로 넘어간다). 지금 시각에서 빼면 콜백이 늦게 불린 만큼이 나온다.
        [[nodiscard]] std::chrono::steady_clock::time_point DueAt() const noexcept { return _nextTick; }

    private:
        void OnExpire();
        void ScheduleNext();

        // 이만큼 늦으면 따라잡지 않고 기준점을 지금으로 리셋한다(몰아서 쏘면 더 밀리는 악순환).
        static constexpr int32_t kBypassFactor = 5;

        std::chrono::milliseconds _interval{};
        std::chrono::steady_clock::time_point _nextTick{};
        Callback _callback;
        std::atomic<bool> _isRunning{false};

        bool _isBypassing{false};
        std::atomic<int64_t> _bypassCount{0};

        // 마지막 멤버여야 한다: 가장 먼저 소멸하며 도는 콜백을 기다리므로 콜백이 만지는 위 멤버가 그동안 살아 있다.
        ThreadpoolTimer _timer;
    };
}
