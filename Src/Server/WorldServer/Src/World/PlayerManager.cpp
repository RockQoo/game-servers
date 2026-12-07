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

    // 두 색인을 같이 지운다. 한쪽만 지우면 그 playerId 로 들어온 변경이 이미 사라진
    // 세션을 가리키게 된다.
    //
    // **그 색인이 이 객체를 가리킬 때만 지운다**(방어용 -- 정상 흐름에선 다른 객체일 일이 없다). CompleteAuth 가 다른 접속의 색인을
    // 덮어쓰지 않고(5차 리뷰 C1-04) 같은 계정의 새 로그인은 옛 접속이 표에서 빠질 때까지 거절되므로, 색인은 늘 이 객체이거나 없다.
    // 그래도 어긋나면 남의 색인을 지워 그 사람의 UnitOfWork 가 전부 "없는 플레이어"로 버려지므로 지키는 쪽으로 둔다.
    if (const auto playerId = it->second->GetPlayerId(); playerId.IsValid())
    {
        if (const auto indexed = _playersByPlayerId.find(playerId);
            indexed != _playersByPlayerId.end() && indexed->second == it->second)
        {
            _playersByPlayerId.erase(indexed);
        }
    }

    _players.erase(it);
}

PlayerManager::EAuthResult PlayerManager::CompleteAuth(const PlayerInfo::SPtr& player, const Common::PlayerId playerId)
{
    // **같은 객체인지까지 본다.** 표에 있기만 하면 통과시키면, 접속이 끊겼다 같은 세션 id 로
    // 다시 들어온 경우에 남의 자리에 색인을 건다.
    const auto it = _players.find(player->clientSessionId);
    if (it == _players.end() || it->second != player)
    {
        return EAuthResult::Disconnected;
    }

    // **남의 색인을 덮어쓰지 않는다**(헤더 주석). playerId 도 세우기 전에 돌아간다 -- 세우면 이 접속의 레인 주인이 바뀐다(BasicProcessor::OwnerOf).
    const auto [indexed, inserted] = _playersByPlayerId.try_emplace(playerId, player);
    if (!inserted && indexed->second != player)
    {
        return EAuthResult::PlayerIdTaken;
    }

    player->SetPlayerId(playerId);

    // **마지막에 세운다.** 이 플래그가 곧 "게임 패킷을 존으로 흘려도 된다"는 신호라,
    // 캐시가 다 채워지기 전에 켜지면 안 된다(PlayerInfo 의 release/acquire 와 짝).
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
    const auto it = _playersByPlayerId.find(playerId);
    return it != _playersByPlayerId.end() ? it->second : nullptr;
}

Common::PlayerId PlayerManager::GetPlayerId(const Core::SessionId clientSessionId) const
{
    const auto it = _players.find(clientSessionId);
    return it != _players.end() ? it->second->GetPlayerId() : Common::PlayerId{};
}

std::vector<PlayerInfo::SPtr> PlayerManager::Snapshot() const
{
    std::vector<PlayerInfo::SPtr> result;
    result.reserve(_players.size());
    for (const auto& [clientSessionId, player] : _players)
    {
        result.push_back(player);
    }
    return result;
}
