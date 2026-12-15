#include "pch.h"
#include "World/PlayerManager.h"

#include "Server/Common/Src/Packet/Wire.h"

void PlayerManager::Add(const Core::SessionId clientSessionId,
                        const Core::Session::SPtr& gatewaySession,
                        const std::chrono::steady_clock::time_point connectedAt)
{
    _players[clientSessionId] = std::make_shared<PlayerInfo>(clientSessionId, gatewaySession, connectedAt);
}

void PlayerManager::Remove(const Core::SessionId clientSessionId)
{
    const auto it = _players.find(clientSessionId);
    if (it == _players.end())
    {
        return;
    }

    // 색인이 이 객체일 때만 지운다(방어용, 정상 흐름에선 늘 이 객체이거나 없다): 어긋난 채 지우면 남의 UnitOfWork 가 전부 버려진다.
    if (const auto playerId = it->second->GetPlayerId(); playerId.IsValid())
    {
        if (const auto indexed = _loggedInPlayers.find(playerId);
            indexed != _loggedInPlayers.end() && indexed->second == it->second)
        {
            _loggedInPlayers.erase(indexed);
        }
    }

    _players.erase(it);
}

PlayerManager::EAuthResult PlayerManager::CompleteAuth(const PlayerInfo::SPtr& player, const Common::PlayerId playerId)
{
    // 같은 객체까지 본다(헤더 주석).
    const auto it = _players.find(player->clientSessionId);
    if (it == _players.end() || it->second != player)
    {
        return EAuthResult::Disconnected;
    }

    // playerId 를 세우기 전에 돌아간다: 세우면 이 접속의 레인 주인이 바뀐다(BasicProcessor::OwnerOf).
    const auto [indexed, inserted] = _loggedInPlayers.try_emplace(playerId, player);
    if (!inserted && indexed->second != player)
    {
        return EAuthResult::PlayerIdTaken;
    }

    player->SetPlayerId(playerId);

    // 마지막에 세운다: 게임 패킷을 존으로 흘려도 된다는 신호라 캐시가 다 차기 전에 켜지면 안 된다(PlayerInfo 의 release/acquire 와 짝).
    player->SetAuthenticated();

    return EAuthResult::Completed;
}

PlayerInfo::SPtr PlayerManager::Get(const Core::SessionId clientSessionId) const
{
    const auto it = _players.find(clientSessionId);
    return it != _players.end() ? it->second : nullptr;
}

PlayerInfo::SPtr PlayerManager::Get(const Common::PlayerId playerId) const
{
    const auto it = _loggedInPlayers.find(playerId);
    return it != _loggedInPlayers.end() ? it->second : nullptr;
}

Common::PlayerId PlayerManager::GetPlayerId(const Core::SessionId clientSessionId) const
{
    const auto it = _players.find(clientSessionId);
    return it != _players.end() ? it->second->GetPlayerId() : Common::PlayerId{};
}

std::vector<PlayerInfo::SPtr> PlayerManager::Snapshot() const
{
    std::vector<PlayerInfo::SPtr> players;
    players.reserve(_players.size());
    for (const auto& [clientSessionId, player] : _players)
    {
        players.push_back(player);
    }
    return players;
}
