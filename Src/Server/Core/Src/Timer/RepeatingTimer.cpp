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
        // 0 이하면 콜백이 곧바로 다시 예약하길 끝없이 되풀이해 스레드 하나를 쉬지 않고 돌린다. "끄기"는 Start 를 건너뛴다.
        if (interval <= std::chrono::milliseconds::zero())
        {
            LOG.Error(ELogCategory::General, "반복 타이머 주기가 0 이하라 시작하지 않는다")
                .KV("IntervalMs", interval.count());
            return;
        }

        _interval = interval;
        _callback = std::move(callback);
        _nextTick = std::chrono::steady_clock::now() + _interval;
        _isRunning.store(true, std::memory_order_release);
        ScheduleNext();
    }

    void RepeatingTimer::Stop()
    {
        _isRunning.store(false, std::memory_order_release);

        // 두 번 지운다: 첫 Cancel 이 기다리는 동안 돌던 콜백이 _isRunning 을 보기 전에 다음 만기를 다시 걸었을 수 있다.
        _timer.Cancel();
        _timer.Cancel();
    }

    void RepeatingTimer::ScheduleNext()
    {
        _timer.ArmAfter(_nextTick - std::chrono::steady_clock::now());
    }

    void RepeatingTimer::OnExpire()
    {
        if (!_isRunning.load(std::memory_order_acquire))
        {
            return;
        }

        // 밀림 판정을 콜백보다 먼저 한다: 한참 늦은 주기를 실행하면 다음 주기가 더 밀린다.
        const auto now = std::chrono::steady_clock::now();
        if (now > _nextTick + _interval * kBypassFactor)
        {
            _bypassCount.fetch_add(1, std::memory_order_relaxed);

            // 들어온 순간에만 남긴다: 매번 찍으면 원인 로그가 밀림 경고로 덮인다.
            if (!_isBypassing)
            {
                _isBypassing = true;
                LOG.Warning(ELogCategory::General, "타이머가 밀려 주기를 건너뛴다")
                    .KV("LateMs", std::chrono::duration_cast<std::chrono::milliseconds>(now - _nextTick).count())
                    .KV("IntervalMs", _interval.count())
                    .KV("BypassCount", _bypassCount.load(std::memory_order_relaxed));
            }

            // 리셋하지 않으면 과거 시각으로 계속 예약해 틱이 폭주한다.
            _nextTick = now + _interval;
        }
        else
        {
            if (_isBypassing)
            {
                _isBypassing = false;
                LOG.Info(ELogCategory::General, "타이머 주기가 정상으로 돌아왔다")
                    .KV("IntervalMs", _interval.count())
                    .KV("BypassCount", _bypassCount.load(std::memory_order_relaxed));
            }

            // 콜백 예외는 여기서 삼킨다: 밖으로 나가면 다음 박자를 걸지 않아 타이머가 조용히 멈춘다(BotServer 틱이 멈춘다).
            if (_callback)
            {
                try
                {
                    _callback();
                }
                catch (const std::exception& ex)
                {
                    LOG.Error(ELogCategory::General, "반복 타이머 콜백 예외, 다음 박자는 그대로 건다").KV("Message", ex.what());
                }
                catch (...)
                {
                    LOG.Error(ELogCategory::General, "반복 타이머 콜백 알 수 없는 예외, 다음 박자는 그대로 건다");
                }
            }

            _nextTick += _interval;
        }

        // 다시 걸기 직전에 한 번 더 본다(Stop 의 두 번째 Cancel 과 짝).
        if (_isRunning.load(std::memory_order_acquire))
        {
            ScheduleNext();
        }
    }
}
