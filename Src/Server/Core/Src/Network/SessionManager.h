#pragma once

#include "Server/Core/Src/Network/SessionId.h"
#include "Server/Core/Src/Network/Session.h"

namespace Core
{
    // 어느 스레드에서든 부를 수 있다. 조회는 shared lock 이라 여러 레인이 동시에 보내도 막히지 않는다.
    class SessionManager
    {
    public:
        void Add(const Session::SPtr& session);
        void Remove(const SessionId id);

        [[nodiscard]] Session::SPtr Find(const SessionId id) const;
        [[nodiscard]] size_t Count() const;

        void ForEach(const std::function<void(const Session::SPtr&)>& func) const;

    private:
        mutable std::shared_mutex _mutex;
        std::unordered_map<SessionId, Session::SPtr> _sessions;
    };
}
