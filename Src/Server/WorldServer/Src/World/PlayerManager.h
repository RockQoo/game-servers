#pragma once

#include "World/PlayerInfo.h"

#include "Server/Common/Gen/Item.h"
#include "Server/Common/Src/Ids.h"
#include "Server/Core/Src/Base/RUID.h"
#include "Server/Core/Src/Network/SessionId.h"
#include "Server/Core/Src/Network/Session.h"
#include "Server/Core/Src/Sync/RwLocked.h"

// 잠금은 표(맵)만 지키고 꺼낸 PlayerInfo 내용은 레인 어피니티가 지킨다(그래서 함수마다 맵 연산 하나).
// 샤딩이 아니라 잠금인 이유: 주인 뽑기(링크 단계 레인)·존 링크 종료처럼 주인이 정해지기 전이거나 여러 사람을 훑는 조회가 있다.
// Get 이 shared_ptr 를 주므로 그 사이 다른 레인이 Remove 해도 꺼낸 객체는 살아 있다(값 복사로 바꾸면 패킷마다 캐시를 베낀다).
class PlayerManager
{
public:
    using RwLocked = Core::RwLocked<PlayerManager>;

    enum class EAuthResult : uint8_t
    {
        // 색인을 걸고 인증을 세웠다
        Completed,
        // 그 사이 접속이 끊겨 표에 그 객체가 없다
        Disconnected,
        // 다른 접속이 이미 그 playerId 로 색인돼 있다(아무것도 바꾸지 않았다)
        PlayerIdTaken,
    };

    // connectedAt: 무패킷 시간 초과는 로그인 전에도 여기서부터 센다.
    void Add(const Core::SessionId clientSessionId, const Core::Session::SPtr& gatewaySession,
             const std::chrono::steady_clock::time_point connectedAt);
    void Remove(const Core::SessionId clientSessionId);

    // playerId·색인·인증 플래그를 한 호출로 세운다: 갈리면 주인만 바뀌고 아직 못 쓰는 상태가 생긴다.
    // 전제: 콘텐츠는 그 전에 PlayerInfo::TryLoadFrom 으로 채운다(플래그가 마지막이어야 한다).
    // 넘긴 객체가 아직 표의 그 객체인지 본다: 그 사이 Remove 됐으면 지워진 사람이 playerId 로 찾힌다(Disconnected).
    // playerId 하나에 접속 하나를 여기서도 지킨다(PlayerIdTaken): 덮어쓰면 같은 계정 둘이 존에 든다(존은 막지 않는다).
    // 정상 흐름에서는 LoginProcessor::TryRefusePreviousConnection 이 먼저 걸러 여기 오지 않는다.
    [[nodiscard]] EAuthResult CompleteAuth(const PlayerInfo::SPtr& player, const Common::PlayerId playerId);

    // playerId 조회는 로그인을 통과한 사람만 찾히므로 "존이 실어 보낸 주인이 진짜인가" 검증을 겸한다.
    [[nodiscard]] PlayerInfo::SPtr Get(const Core::SessionId clientSessionId) const;
    [[nodiscard]] PlayerInfo::SPtr Get(const Common::PlayerId playerId) const;

    // 링크 단계 레인(Gateway·존)이 사람 레인을 고를 때 부른다(BasicProcessor::OwnerOf). SPtr 가 아닌 이유: 패킷마다 참조 카운트 증감을 치르지 않게.
    [[nodiscard]] Common::PlayerId GetPlayerId(const Core::SessionId clientSessionId) const;

    [[nodiscard]] size_t Count() const noexcept { return _players.size(); }

    // 잠금을 쥔 채 콜백을 돌리지 않으려고 목록으로 뜬다(안에서 다시 조회하면 재진입).
    // 사람 수만큼 shared_ptr 를 복사하므로 패킷마다 도는 길에는 쓰지 않는다.
    // 한계: KeepAlive 검사가 1초마다 전원을 복사한다(측정 전). 보이면 잠금 안에서 후보만 모은다.
    [[nodiscard]] std::vector<PlayerInfo::SPtr> Snapshot() const;

private:
    std::unordered_map<Core::SessionId, PlayerInfo::SPtr> _players;

    // 로그인 뒤에만 채워진다.
    std::unordered_map<Common::PlayerId, PlayerInfo::SPtr> _loggedInPlayers;
};
