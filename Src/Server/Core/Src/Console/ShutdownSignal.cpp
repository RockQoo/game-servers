#include "pch.h"
#include "Server/Core/Src/Console/ShutdownSignal.h"

namespace Core
{
    namespace
    {
        // 콜백 호출과 해제가 겹치지 않게 같은 뮤텍스로 막는다.
        std::mutex s_mutex;
        ShutdownSignal::Callback s_callback;

        // 창 닫기 처리기가 종료 끝을 기다린다. s_mutex 와 따로 둔다: 기다리는 동안 소멸자가 s_mutex 를 잡을 수 있게.
        std::mutex s_finishedMutex;
        std::condition_variable s_finishedChanged;
        bool s_isFinished{false};

        // OS 는 창 닫기·로그오프·시스템 종료 처리기를 약 5초 기다린 뒤 프로세스를 끝낸다: 그 안에서 돌아가야 마지막 로그가 남는다.
        constexpr std::chrono::milliseconds kCloseWaitLimit{4000};
    }

    ShutdownSignal::~ShutdownSignal()
    {
        ::SetConsoleCtrlHandler(&ShutdownSignal::OnConsoleCtrl, FALSE);
        MarkFinished();

        // 도는 중인 콜백이 있으면 여기서 기다린다(콜백은 뮤텍스를 쥔 채 돈다).
        const std::lock_guard lock(s_mutex);
        s_callback = nullptr;
    }

    void ShutdownSignal::Install(Callback callback)
    {
        {
            const std::lock_guard lock(s_mutex);
            s_callback = std::move(callback);
        }
        ::SetConsoleCtrlHandler(&ShutdownSignal::OnConsoleCtrl, TRUE);
    }

    void ShutdownSignal::InstallStop(std::function<void()> stop)
    {
        Install([stop = std::move(stop)](const std::string_view signalName)
        {
            LOG.Info(ELogCategory::General, "시그널 수신, 종료 절차 시작").KV("Signal", signalName);
            stop();
        });
    }

    void ShutdownSignal::MarkFinished() const
    {
        {
            const std::lock_guard lock(s_finishedMutex);
            s_isFinished = true;
        }
        s_finishedChanged.notify_all();
    }

    BOOL WINAPI ShutdownSignal::OnConsoleCtrl(const DWORD ctrlType)
    {
        std::string_view name;
        bool isProcessEndingOnReturn = false;
        switch (ctrlType)
        {
        case CTRL_C_EVENT:        name = "CTRL_C"; break;
        case CTRL_BREAK_EVENT:    name = "CTRL_BREAK"; break;
        case CTRL_CLOSE_EVENT:    name = "CTRL_CLOSE"; isProcessEndingOnReturn = true; break;
        case CTRL_LOGOFF_EVENT:   name = "CTRL_LOGOFF"; isProcessEndingOnReturn = true; break;
        case CTRL_SHUTDOWN_EVENT: name = "CTRL_SHUTDOWN"; isProcessEndingOnReturn = true; break;
        default:
            return FALSE;
        }

        {
            const std::lock_guard lock(s_mutex);
            if (s_callback)
            {
                s_callback(name);
            }
        }

        // 창 닫기 등은 TRUE 를 돌려줘도 처리기가 돌아오는 순간 OS 가 프로세스를 끝낸다: 종료 절차가 끝날 때까지 여기서 붙잡는다.
        if (isProcessEndingOnReturn)
        {
            std::unique_lock lock(s_finishedMutex);
            (void)s_finishedChanged.wait_for(lock, kCloseWaitLimit, [] { return s_isFinished; });
        }

        // TRUE: Ctrl+C·Break 의 기본 처리(즉시 종료)를 막아 서버가 순서대로 내려가게 한다.
        return TRUE;
    }
}
