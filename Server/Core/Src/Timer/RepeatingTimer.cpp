#include "pch.h"
#include "Server/Core/Src/Timer/RepeatingTimer.h"

namespace Core
{
    RepeatingTimer::RepeatingTimer()
        : _timer([this] { OnExpire(); })
    {
    }

    RepeatingTimer::~RepeatingTimer()
    {
        Stop();
    }

    void RepeatingTimer::Start(const std::chrono::milliseconds interval, Callback callback)
    {
        // **0 이하 주기는 받지 않는다.** 다음 예약 시각이 늘 지금 이전이 되어, 만기 콜백이
        // 곧바로 다시 예약하는 일을 끝없이 반복하며 스레드 하나를 쉬지 않고 돌린다.
        // "끄기"를 뜻하는 0 은 부르는 쪽이 Start 를 건너뛰어 표현한다.
        if (interval <= std::chrono::milliseconds::zero())
        {
            LOG.Error(ELogCategory::General, "반복 타이머 주기가 0 이하라 시작하지 않는다")
                .KV("IntervalMs", interval.count());
            return;
        }

        _interval = interval;
        _callback = std::move(callback);
        _nextTick = std::chrono::steady_clock::now() + _interval;
        _running.store(true, std::memory_order_release);
        ScheduleNext();
    }

    void RepeatingTimer::Stop()
    {
        _running.store(false, std::memory_order_release);

        // **두 번 지운다.** 첫 Cancel 이 기다리는 동안 이미 돌던 콜백이 _running 을 보기 전에 다음 만기를
        // 다시 걸었을 수 있다. 두 번째 Cancel 은 그 만기를 지우고, 그 뒤로는 콜백이 _running == false 를
        // 보므로 더는 걸리지 않는다.
        _timer.Cancel();
        _timer.Cancel();
    }

    void RepeatingTimer::ScheduleNext()
    {
        _timer.ArmAfter(_nextTick - std::chrono::steady_clock::now());
    }

    void RepeatingTimer::OnExpire()
    {
        if (!_running.load(std::memory_order_acquire))
        {
            return;
        }

        // **밀림 판정을 콜백보다 먼저 한다.** 이미 한참 늦은 주기를 굳이 실행하면 다음
        // 주기가 더 밀린다 -- 따라잡지 않고 이번 회차를 통째로 버리는 것이 요점이다.
        const auto now = std::chrono::steady_clock::now();
        if (now > _nextTick + _interval * kBypassFactor)
        {
            _bypassCount.fetch_add(1, std::memory_order_relaxed);

            // 밀려 있는 동안은 매 주기가 여기로 들어오므로, 들어온 순간에만 남긴다.
            // 매번 찍으면 정작 원인을 봐야 할 때 로그가 밀림 경고로 덮인다.
            if (!_bypassing)
            {
                _bypassing = true;
                LOG.Warning(ELogCategory::General, "타이머가 밀려 주기를 건너뛴다")
                    .KV("LateMs", std::chrono::duration_cast<std::chrono::milliseconds>(now - _nextTick).count())
                    .KV("IntervalMs", _interval.count())
                    .KV("BypassCount", _bypassCount.load(std::memory_order_relaxed));
            }

            // 기준점을 현재로 리셋한다. 안 하면 과거 시각으로 계속 예약해 틱이 폭주한다.
            _nextTick = now + _interval;
        }
        else
        {
            if (_bypassing)
            {
                _bypassing = false;
                LOG.Info(ELogCategory::General, "타이머 주기가 정상으로 돌아왔다")
                    .KV("IntervalMs", _interval.count())
                    .KV("BypassCount", _bypassCount.load(std::memory_order_relaxed));
            }

            if (_callback)
            {
                _callback();
            }

            _nextTick += _interval;
        }

        // 다시 걸기 직전에 한 번 더 본다. Stop 이 그 사이에 불렸으면 걸지 않는다(Stop 주석의 두 번째 Cancel).
        if (_running.load(std::memory_order_acquire))
        {
            ScheduleNext();
        }
    }
}
