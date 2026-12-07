#pragma once

#include "World/PlayerInfo.h"

#include "Server/Common/Src/CurrencyType.h"
#include "Server/Common/Src/Ids.h"
#include "Server/Core/Src/Base/RUID.h"
#include "Server/Core/Src/Network/SessionId.h"
#include "Server/Core/Src/Network/Session.h"
#include "Server/Core/Src/Sync/RwLocked.h"

// 접속 중인 플레이어 전원을 담는 **표**. 라우팅 테이블 + 브로드캐스트 대상 목록을 겸한다.
//
// **이 클래스의 락은 표를 지키지, 그 안의 사람을 지키지 않는다.** 꺼내 온 PlayerInfo 의
// 내용은 어피니티가 보호한다(그쪽 클래스 주석). 그래서 여기 있는 함수는 전부 **맵 연산
// 하나**로 끝나고, 임계 구역이 짧다.
//
// **왜 샤딩이 아니라 락인가**: World는 Zone과 스레드 모델이 다르다. Zone은 모든 일이
// 어피니티로 스레드가 고정되지만, World는 게이트웨이 수신구(주인 뽑기)와 존 링크 종료 처리처럼
// 주인이 정해지기 전이거나 여러 사람을 훑는 조회가 있어 표 자체는 어느 스레드에서든 열린다.
//
//   조회 -> `players->Get(...)`         (const = shared_lock)
//   변경 -> `players.WLock()->Add(...)` (비const = unique_lock)
//
// **꺼낸 뒤에는 락이 없다** -- Get 이 shared_ptr 를 돌려주므로, 그 사이 다른 레인이
// Remove 해도 그 사람 객체는 살아 있다. 예전에 PlayerInfo 를 값으로 복사해 돌려주던
// 이유가 이것이었고(참조를 주면 락 밖에서 댕글링), 그 복사가 중계 프레임마다 우편 맵과
// 재화 맵을 통째로 베끼고 있었다.
class PlayerManager
{
public:
    using RwLocked = Core::RwLocked<PlayerManager>;

    // CompleteAuth 의 결과.
    enum class EAuthResult : uint8_t
    {
        Completed,       // 색인을 걸고 인증을 세웠다
        Disconnected,    // 그 사이 접속이 끊겨 표에 그 객체가 없다
        PlayerIdTaken,   // 다른 접속이 이미 그 playerId 로 색인돼 있다(아무것도 바꾸지 않았다)
    };

    // connectedAt: 접속 시각. 무패킷 시간 초과가 로그인 전에도 여기서부터 센다(PlayerInfo 생성자).
    void Add(const Core::SessionId clientSessionId, const Core::Session::SPtr& gatewaySession,
             const std::chrono::steady_clock::time_point connectedAt);
    void Remove(const Core::SessionId clientSessionId);

    // 로그인 성공을 확정한다. **playerId 를 세우고 색인을 걸고 인증 플래그를 세우는 것까지가
    // 한 호출이다** -- 셋이 갈리면 그 사이에 주인만 바뀌고 아직 못 쓰는 상태가 생긴다.
    // 콘텐츠는 그 전에 호출부가 PlayerInfo::LoadFrom 으로 채워 둔다(플래그가 마지막이어야
    // 하므로 순서가 그렇게 갈린다).
    //
    // **넘긴 SPtr 이 아직 표에 있는 그 객체인지 확인한다** -- 콘텐츠를 채우는 사이에
    // Remove 가 지나갔으면 색인만 살아남아 "지워진 사람이 playerId 로 찾히는" 상태가 된다(Disconnected).
    //
    // **playerId 하나에 접속 하나를 여기서도 지킨다**(5차 리뷰 C1-04). 다른 접속이 그 playerId 로 이미 색인돼 있으면 덮어쓰지 않고
    // PlayerIdTaken 이다 -- 덮어쓰면 같은 계정 둘이 존에 들고(존은 이를 막지 않는다) 옛 접속은 색인을 잃는다. 정상 흐름에서는 호출부의
    // 인증 확정 직전 검사(LoginProcessor::RefusePreviousConnection, 같은 playerId DB 레인)가 먼저 걸러 여기 오지 않는다.
    [[nodiscard]] EAuthResult CompleteAuth(const PlayerInfo::SPtr& player, const Common::PlayerId playerId);

    // **입구가 둘이라 조회도 둘이다.** 게이트웨이 쪽에서 오는 일은 clientSessionId를,
    // 존에서 올라온 일(UnitOfWork 스트림 등)은 playerId를 들고 온다. playerId 쪽은
    // **로그인을 통과한 사람만 찾히므로**, 그 조회가 곧 "존이 실어 보낸 주인이 진짜인가"의
    // 검증을 겸한다.
    [[nodiscard]] PlayerInfo::SPtr Get(const Core::SessionId clientSessionId) const;
    [[nodiscard]] PlayerInfo::SPtr Get(const Common::PlayerId playerId) const;

    // 레인을 정하려고 playerId 만 꺼낸다. **I/O 스레드에서도 불린다**(G2WHandler) --
    // 주인을 알아야 어느 레인에 넣을지 정해지는데, 그 시점에는 아직 레인이 없다.
    // SPtr 를 돌려주지 않는 이유는 참조 카운트 증감을 패킷마다 치르지 않으려는 것이다.
    [[nodiscard]] Common::PlayerId GetPlayerId(const Core::SessionId clientSessionId) const;

    [[nodiscard]] size_t Count() const noexcept { return _players.size(); }

    // 전원을 SPtr 목록으로 뜬다. **락을 잡은 채로 콜백을 돌리지 않는다** -- 예전 ForEach는
    // 읽기 락 안에서 전송까지 해서, 그 안에서 매니저를 다시 조회하면 재진입이었다.
    // 존 링크가 끊겼을 때와 무패킷 시간 초과 검사(TIMER, keepalive.check_interval_ms 마다)가 쓴다 -- 사람 수만큼 shared_ptr 를 복사하므로
    // 패킷마다 도는 길에는 쓰지 않는다.
    [[nodiscard]] std::vector<PlayerInfo::SPtr> Snapshot() const;

private:
    std::unordered_map<Core::SessionId, PlayerInfo::SPtr> _players;

    // playerId -> 그 사람. **로그인 뒤에만 채워진다** -- 그 전에는 playerId 가 없다.
    // 게이트웨이 쪽 입구는 세션 id 로, 존 쪽 입구는 playerId 로 들어와서 두 입구를 잇는다.
    std::unordered_map<Common::PlayerId, PlayerInfo::SPtr> _playersByPlayerId;
};
