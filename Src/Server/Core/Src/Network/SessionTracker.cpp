#include "pch.h"
#include "Server/Core/Src/Network/SessionTracker.h"

namespace Core
{
    bool SessionTracker::TryAdd(const Session::SPtr& session)
    {
        const std::lock_guard lock(_mutex);
        if (_isClosed)
        {
            return false;
        }
        if (_sessions.size() >= _pruneAt)
        {
            std::erase_if(_sessions, [](const Session::WPtr& weak) { return weak.expired(); });
            // 살아 있는 수의 두 배에서 다시 거른다 -- 거르는 비용이 Add 횟수에 고르게 나뉜다.
            _pruneAt = std::max<size_t>(kMinPruneAt, _sessions.size() * 2);
        }
        _sessions.push_back(session);
        return true;
    }

    void SessionTracker::CloseAll()
    {
        // 꺼낸 뒤 잠금 밖에서 Close 한다(그동안 accept 스레드의 Add 가 기다리지 않게).
        std::vector<Session::SPtr> liveSessions;
        {
            const std::lock_guard lock(_mutex);
            for (const auto& weak : _sessions)
            {
                if (auto session = weak.lock())
                {
                    liveSessions.push_back(std::move(session));
                }
            }
            _sessions.clear();
            _isClosed = true;
        }
        for (const auto& session : liveSessions)
        {
            session->Close();
        }
    }
}
