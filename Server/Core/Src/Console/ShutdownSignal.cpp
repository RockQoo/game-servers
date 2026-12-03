#include "pch.h"
#include "Server/Core/Src/Console/ShutdownSignal.h"

namespace Core
{
    namespace
    {
        // 처리기는 전역 함수라 콜백을 전역에 둔다. 콜백 호출과 해제가 겹치지 않게 같은 뮤텍스로 막는다.
        std::mutex s_mutex;
        ShutdownSignal::Callback s_callback;
    }

    ShutdownSignal::~ShutdownSignal()
    {
        ::SetConsoleCtrlHandler(&ShutdownSignal::OnConsoleCtrl, FALSE);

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

    BOOL WINAPI ShutdownSignal::OnConsoleCtrl(const DWORD ctrlType)
    {
        std::string_view name;
        switch (ctrlType)
        {
        case CTRL_C_EVENT:     name = "CTRL_C"; break;
        case CTRL_BREAK_EVENT: name = "CTRL_BREAK"; break;
        default:
            // 창 닫기·로그오프·시스템 종료는 OS 가 곧 프로세스를 끝내므로 기본 처리에 맡긴다.
            return FALSE;
        }

        const std::lock_guard lock(s_mutex);
        if (s_callback)
        {
            s_callback(name);
        }
        // TRUE = 처리했다. 기본 처리(즉시 종료)를 막고, 서버가 순서대로 내려가게 한다.
        return TRUE;
    }
}
