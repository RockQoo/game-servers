#pragma once

#include "Server/Core/Src/Network/Session.h"

namespace Core
{
    // 종료 때 남은 연결을 닫으려고 세션을 적어 둔다(이유: Service::Stop 주석).
    // 약한 참조인 이유: 이 목록이 세션 수명을 늘리면 안 된다.
    class SessionTracker
    {
    public:
        // CloseAll() 뒤에는 false: 종료와 겹쳐 막 만든 세션이 닫히지 않은 채 남지 않게 부르는 쪽이 시작하지 않고 버린다.
        [[nodiscard]] bool Add(const Session::SPtr& session);

        // 전제: 워커가 아직 돌 때 부른다(Close 가 소켓 닫기를 워커에 넣는다).
        void CloseAll();

    private:
        std::mutex _mutex;
        std::vector<std::weak_ptr<Session>> _sessions;
        size_t _pruneAt{64};   // 이 크기를 넘으면 해제된 항목을 걸러낸다(Add 마다 훑지 않게)
        bool _closed{false};
    };
}
