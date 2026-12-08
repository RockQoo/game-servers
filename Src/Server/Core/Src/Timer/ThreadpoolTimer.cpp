#include "pch.h"
#include "Server/Core/Src/Timer/ThreadpoolTimer.h"

#include "Server/Core/Src/Base/CoreException.h"

namespace Core
{
    ThreadpoolTimer::ThreadpoolTimer(Callback onExpire)
        : _onExpire(std::move(onExpire))
    {
        // 자동 리셋이어야 한다: 대기가 풀리며 비신호로 돌아가 다음 만기 전에 다시 걸어도 곧바로 풀리지 않는다.
        _timer = ::CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        if (_timer == nullptr)
        {
            throw CoreException(ECoreErrorCode::SystemError,
                                      "CreateWaitableTimerExW 실패: " + std::to_string(::GetLastError()));
        }

        _wait = ::CreateThreadpoolWait(&ThreadpoolTimer::OnSignaled, this, nullptr);
        if (_wait == nullptr)
        {
            const auto error = ::GetLastError();
            ::CloseHandle(_timer);
            throw CoreException(ECoreErrorCode::SystemError,
                                      "CreateThreadpoolWait 실패: " + std::to_string(error));
        }
    }

    ThreadpoolTimer::~ThreadpoolTimer()
    {
        Cancel();
        ::CloseThreadpoolWait(_wait);
        ::CloseHandle(_timer);
    }

    void ThreadpoolTimer::ArmAfter(const std::chrono::nanoseconds delay)
    {
        // 상대 시각은 음수 100ns 단위다(양수면 절대 시각으로 읽힌다).
        const auto ticks = std::max<int64_t>(delay.count() / 100, 0);
        LARGE_INTEGER dueTime{};
        dueTime.QuadPart = -ticks;

        // 대기는 한 번 풀리면 끝나 매번 다시 등록한다. 등록 전에 울려도 신호 상태로 남아 만기를 잃지 않는다.
        if (!::SetWaitableTimerEx(_timer, &dueTime, 0, nullptr, nullptr, nullptr, 0))
        {
            LOG.Error(ELogCategory::General, "SetWaitableTimerEx 실패").KV("Error", ::GetLastError());
            return;
        }
        ::SetThreadpoolWait(_wait, _timer, nullptr);
    }

    void ThreadpoolTimer::Cancel()
    {
        // 순서: 대기 해제 → 콜백 기다림(시작 안 한 것은 버림) → 타이머 멈춤. 타이머를 먼저 멈추면 그 사이 콜백이 다시 걸 수 있다.
        ::SetThreadpoolWait(_wait, nullptr, nullptr);
        ::WaitForThreadpoolWaitCallbacks(_wait, TRUE);
        ::CancelWaitableTimer(_timer);
    }

    void CALLBACK ThreadpoolTimer::OnSignaled(PTP_CALLBACK_INSTANCE /*instance*/, const PVOID context,
                                              PTP_WAIT /*wait*/, TP_WAIT_RESULT /*result*/)
    {
        auto* const self = static_cast<ThreadpoolTimer*>(context);

        // 스레드풀 스레드에서 예외가 새면 프로세스가 끝난다.
        try
        {
            self->_onExpire();
        }
        catch (const std::exception& ex)
        {
            LOG.Error(ELogCategory::General, "타이머 콜백 예외").KV("Message", ex.what());
        }
    }
}
