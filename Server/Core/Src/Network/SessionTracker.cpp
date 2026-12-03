#include "pch.h"
#include "Server/Core/Src/Network/SessionTracker.h"

namespace Core
{
    bool SessionTracker::Add(const Session::SPtr& session)
    {
        const std::lock_guard lock(_mutex);
        if (_closed)
        {
            return false;
        }
        if (_sessions.size() >= _pruneAt)
        {
            std::erase_if(_sessions, [](const std::weak_ptr<Session>& weak) { return weak.expired(); });
            // 살아 있는 수의 두 배에서 다시 거른다 -- 거르는 비용이 Add 횟수에 고르게 나뉜다.
            _pruneAt = std::max<size_t>(64, _sessions.size() * 2);
        }
        _sessions.push_back(session);
        return true;
    }

    void SessionTracker::CloseAll()
    {
        // 잠금 안에서 Close 를 부르지 않는다. Close 는 워커에 일을 넣을 뿐이지만, 꺼내 둔 뒤 부르면
        // 그동안 accept 스레드의 Add 가 기다리지 않는다.
        std::vector<Session::SPtr> live;
        {
            const std::lock_guard lock(_mutex);
            for (const auto& weak : _sessions)
            {
                if (auto session = weak.lock())
                {
                    live.push_back(std::move(session));
                }
            }
            _sessions.clear();
            _closed = true;
        }
        for (const auto& session : live)
        {
            session->Close();
        }
    }
}
