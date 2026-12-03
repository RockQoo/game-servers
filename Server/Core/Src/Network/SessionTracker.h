#pragma once

#include "Server/Core/Src/Network/Session.h"

namespace Core
{
    // 이 Service 가 만든 세션을 **약한 참조로** 적어 두는 목록. 종료 때 남은 연결을 모두 닫으려고 둔다.
    //
    // 왜 필요한가: 세션은 걸어 둔 수신 작업(keepAlive)이 자기를 붙잡아 살아 있다. 연결이 살아 있는 채로
    // I/O 스레드를 세우면 그 수신은 영영 완료되지 않아, 세션도 소켓도 해제되지 않고 상대는 끊김을 모른다.
    // 그래서 워커를 세우기 **전에** 여기 적힌 세션을 닫는다 -- 소켓이 닫히면 걸린 작업이 실패로 돌아와
    // keepAlive 를 놓는다.
    //
    // 약한 참조인 이유: 이 목록이 세션 수명을 늘리면 안 된다. 연결이 끊겨 해제된 세션은 저절로 빠진다.
    class SessionTracker
    {
    public:
        // accept·connect 완료 스레드에서 불린다. **CloseAll() 뒤에는 받지 않고 false** 를 돌려준다 --
        // 종료와 겹쳐 막 만들어진 세션이 목록에 빠진 채 남지 않게, 부르는 쪽이 그 세션을 시작하지 않고 버린다.
        [[nodiscard]] bool Add(const Session::SPtr& session);

        // 살아 있는 세션을 모두 Close() 한다. Close 는 소켓 닫기를 그 세션의 워커에 넣으므로,
        // **워커가 아직 돌 때** 불러야 한다(Service::Stop 이 워커를 세우기 전에 부른다).
        void CloseAll();

    private:
        std::mutex _mutex;
        std::vector<std::weak_ptr<Session>> _sessions;
        size_t _pruneAt{64};
        bool _closed{false};   // 이 크기를 넘으면 해제된 항목을 걸러낸다(Add 마다 훑지 않게)
    };
}
