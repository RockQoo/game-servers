#include "pch.h"
#include "Server/Core/Src/Network/SessionManager.h"
#include "Server/Core/Src/Network/Session.h"

namespace Core
{
    void SessionManager::Add(const Session::SPtr& session)
    {
        std::unique_lock lock(_mutex);
        _sessions.emplace(session->Id(), session);
    }

    void SessionManager::Remove(const SessionId id)
    {
        std::unique_lock lock(_mutex);
        _sessions.erase(id);
    }

    Session::SPtr SessionManager::Find(const SessionId id) const
    {
        std::shared_lock lock(_mutex);
        const auto it = _sessions.find(id);
        return it != _sessions.end() ? it->second : nullptr;
    }

    size_t SessionManager::Count() const
    {
        std::shared_lock lock(_mutex);
        return _sessions.size();
    }

    void SessionManager::ForEach(const std::function<void(const Session::SPtr&)>& func) const
    {
        std::shared_lock lock(_mutex);
        for (const auto& [id, session] : _sessions)
        {
            func(session);
        }
    }
}
