#include "pch.h"
#include "Server/Core/Src/Timer/ThreadpoolTimer.h"

#include "Server/Core/Src/Base/CoreException.h"

namespace Core
{
    ThreadpoolTimer::ThreadpoolTimer(Callback onExpire)
        : _onExpire(std::move(onExpire))
    {
        // 수동 리셋 플래그를 주지 않았으므로 **자동 리셋** 타이머다. 대기가 풀리면서 비신호로 돌아가므로,
        // 다음 만기 전까지 대기를 다시 걸어도 곧바로 풀리지 않는다.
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
        // 상대 시각은 **음수 100ns 단위**로 준다(양수면 절대 시각으로 읽힌다). 0 이면 곧바로 신호가 된다.
        const auto ticks = std::max<int64_t>(delay.count() / 100, 0);
        LARGE_INTEGER dueTime{};
        dueTime.QuadPart = -ticks;

        // 대기는 한 번 풀리면 끝나므로 걸 때마다 다시 등록한다. 타이머를 먼저 걸어도 되는 이유: 등록 전에
        // 이미 울렸다면 타이머가 신호 상태로 남아 있다가 등록하자마자 풀린다(만기를 잃지 않는다).
        if (!::SetWaitableTimerEx(_timer, &dueTime, 0, nullptr, nullptr, nullptr, 0))
        {
            LOG.Error(ELogCategory::General, "SetWaitableTimerEx 실패").KV("Error", ::GetLastError());
            return;
        }
        ::SetThreadpoolWait(_wait, _timer, nullptr);
    }

    void ThreadpoolTimer::Cancel()
    {
        // 순서: 대기 등록을 먼저 풀고 → 큐에 들어갔지만 시작하지 않은 콜백은 버리고(TRUE) 도는 콜백은
        // 기다린 뒤 → 타이머를 멈춘다. 타이머를 먼저 멈추면 그 사이 콜백이 다시 걸 수 있다.
        ::SetThreadpoolWait(_wait, nullptr, nullptr);
        ::WaitForThreadpoolWaitCallbacks(_wait, TRUE);
        ::CancelWaitableTimer(_timer);
    }

    void CALLBACK ThreadpoolTimer::OnSignaled(PTP_CALLBACK_INSTANCE /*instance*/, const PVOID context,
                                              PTP_WAIT /*wait*/, TP_WAIT_RESULT /*result*/)
    {
        auto* const self = static_cast<ThreadpoolTimer*>(context);

        // 스레드풀 스레드에서 예외가 새면 프로세스가 끝난다. 콜백 하나의 실패로 서버를 내리지 않는다.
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
