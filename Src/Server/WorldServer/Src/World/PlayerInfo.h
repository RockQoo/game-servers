#pragma once

#include "Server/Core/Src/Db/DbCommand.h"
#include "World/CurrencyCache.h"
#include "World/ItemCache.h"
#include "World/LevelCache.h"
#include "World/MailCache.h"
#include "World/ZoneRegistry.h"

#include "Server/Common/Src/CharacterClass.h"
#include "Server/Common/Src/Ids.h"
#include "Server/Common/Src/TaskKind.h"
#include "Server/Common/Src/Packet/WorldPackets.h"
#include "Server/Core/Src/Network/SessionId.h"
#include "Server/Core/Src/Network/Session.h"

// 접속 중인 플레이어 한 명에 대해 World가 아는 전부.
//
// **이 객체가 그 사람의 유일한 보관처다.** DB 왕복처럼 나중에 다른 스레드에서 이어지는
// 일은 주인(로그인 전 clientSessionId / 뒤 playerId)만 들고 다니다가 여기서 되찾는다 --
// 게이트웨이 세션이나 이름을 콜백마다 따로 실어 나르면 같은 사실이 두 군데에 생긴다.
//
// **Zone의 Player와 다른 것**: 저쪽은 좌표를 갖고 틱을 받는 게임 개체이고, 이쪽은 라우팅
// 정보 + 콘텐츠 캐시다. 그래서 같은 사람인데 타입이 둘이고, 둘 사이를 오가는 것은
// W2ZEnterZone 한 패킷뿐이다.
//
// ── 스레드 규약 ──────────────────────────────────────────────────────────────
//
// **PlayerManager의 락은 이 객체가 아니라 그 표(맵)를 지킨다.** 꺼내 온 뒤의 내용은
// 락으로 지키지 않고 **어피니티**로 지킨다 -- 그 사람에 관한 메시지는 전부 한 주인
// (로그인 전 clientSessionId / 뒤 playerId)으로 모여 한 레인에서 순서대로 돌기 때문이다.
// 그래서 필드가 셋으로 갈린다:
//
//   ① 만들 때 확정되고 안 바뀐다      어느 레인에서 읽어도 안전
//   ② 남의 레인도 읽는다              원자값으로 둔다(아래 여섯뿐이다)
//   ③ 그 사람 레인 전용               맨몸. 락도 원자값도 없다
//
// **②를 늘리지 않는 것이 이 구조의 핵심이다.** 새 필드는 기본이 ③이고, 남의 레인에서
// 읽어야 할 일이 생기면 그 일을 그 사람 레인으로 보내는 쪽을 먼저 검토한다.
struct PlayerInfo
{
    // 이 타입은 **shared_ptr로만 소유된다.** 표에서 꺼낸 뒤에도 그 사람이 살아 있어야
    // 하므로(접속 종료가 다른 레인에서 표를 지울 수 있다) 소유권을 같이 들고 나간다.
    using SPtr = std::shared_ptr<PlayerInfo>;

    // connectedAt: 접속 시각(무패킷 시간 초과는 로그인 전에도 여기서부터 센다, KeepAlivePolicy). **기본값이 없다**(4차 리뷰 C1-03) --
    // 빠뜨려 시계 0점이 들어가면 실제 시계에서는 접속하자마자 시간 초과다. 시각이 상관없는 테스트도 명시해 넘긴다.
    PlayerInfo(const Core::SessionId clientSessionId, const Core::Session::SPtr& gatewaySession,
               const std::chrono::steady_clock::time_point connectedAt)
        : clientSessionId(clientSessionId)
        , gatewaySession(gatewaySession)
        , _lastReceive(connectedAt.time_since_epoch().count())
    {
    }

    // 표 안에서만 살고 SPtr로만 오가므로 복사할 일이 없다. 원자값 때문에 어차피 복사
    // 불가지만, 의도를 코드에 적어 둔다.
    PlayerInfo(const PlayerInfo&) = delete;
    PlayerInfo& operator=(const PlayerInfo&) = delete;

    // ── ① 만들 때 확정 ──────────────────────────────────────────────────────
    // 표에서 꺼낸 키와 같은 값이다. 목록으로 떠서 넘길 때 주인을 잃지 않으려고 안에도 둔다.
    const Core::SessionId clientSessionId{};

    // 이 클라이언트에게 보낼 때 쓸 게이트웨이 링크. **클라이언트의 소켓이 아니다** --
    // Gateway가 여러 대면 "이 사람은 몇 번 게이트웨이 경유"를 가리키게 된다.
    // 공지가 남의 레인에서 읽지만, 여기 들어간 뒤로 바뀌지 않아 안전하다.
    const Core::Session::SPtr gatewaySession;

    // ── ② 남의 레인도 읽는다 ────────────────────────────────────────────────
    // playerId: **레인을 정하려고 읽는다**(BasicProcessor::OwnerOf). 아직 레인이 안 정해진
    //           게이트웨이 수신구에서 읽으므로 어피니티로는 원리상 못 덮는다.
    // zoneId:   존 링크 레인이 읽는다(끊긴 존에 있던 사람 찾기).
    // authenticated: 로그인 이음매에서 두 레인에 걸친다.
    //
    // 셋 다 **읽는 쪽이 조금 낡은 값을 봐도 되는 자리**다 -- 락이었을 때도 락을 놓는 순간
    // 낡았다. 대신 찢어진 값을 보지 않는 것만 보장하면 된다.
    [[nodiscard]] Common::PlayerId GetPlayerId() const noexcept
    {
        return Common::PlayerId{_playerId.load(std::memory_order_relaxed)};
    }
    void SetPlayerId(const Common::PlayerId value) noexcept
    {
        _playerId.store(value.Value(), std::memory_order_relaxed);
    }

    // 지금 있는 존·채널. **둘을 한 원자 값에 묶는다** -- 따로 두면 다른 레인이 읽는 사이에 존만 바뀌고 채널은
    // 옛 값인 조합(있지도 않은 존·채널)을 볼 수 있다.
    [[nodiscard]] ZoneKey GetZoneKey() const noexcept
    {
        const auto packed = _zoneKey.load(std::memory_order_relaxed);
        return ZoneKey{Common::ZoneId{static_cast<Common::ZoneId::ValueType>(packed >> 16)},
                       Common::ChannelId{static_cast<Common::ChannelId::ValueType>(packed & 0xFFFF)}};
    }
    [[nodiscard]] Common::ZoneId GetZoneId() const noexcept { return GetZoneKey().zoneId; }

    // 배정을 바꾼다. 존·채널의 인원 수는 부르는 쪽(BasicProcessor::MoveToZone)이 같이 고친다.
    void SetZoneKey(const ZoneKey key) noexcept
    {
        _zoneKey.store((static_cast<uint64_t>(key.zoneId.Value()) << 16) | key.channel.Value(),
                       std::memory_order_relaxed);
    }

    // **이 플래그가 켜지기 전에 캐시가 다 차 있어야 한다.** 켜지는 순간 그 세션의 게임
    // 패킷이 존으로 흐르기 시작한다. release/acquire 로 짝을 맞춰, 플래그를 본 스레드는
    // 그 앞에 채워진 우편·재화도 반드시 같이 본다.
    [[nodiscard]] bool IsAuthenticated() const noexcept
    {
        return _authenticated.load(std::memory_order_acquire);
    }
    void SetAuthenticated() noexcept
    {
        _authenticated.store(true, std::memory_order_release);
    }

    // **접속은 끊겼지만 존의 퇴장 완료(Z2WLeaveZoneDone)를 기다리는 중.** 이 동안 캐시를
    // 지우지 않아야 종료 직전 요청의 UnitOfWork 가 늦게 와도 반영된다. 켜진 뒤의 존 이동 요청은
    // 버린다. 존 링크가 끊겨 응답이 올 수 없으면 링크 해제 쪽이 지운다(RemoveZoneLink) --
    // 그쪽은 다른 레인이라 원자값이다.
    [[nodiscard]] bool IsLeaving() const noexcept
    {
        return _leaving.load(std::memory_order_acquire);
    }
    void BeginLeaving() noexcept
    {
        _leaving.store(true, std::memory_order_release);
    }

    // **이 클라이언트의 패킷을 마지막으로 받은 시각**(steady_clock, 무패킷 시간 초과용). 접속 시각으로 시작하고(생성자), 그 사람 레인(BASIC)이
    // 클라이언트 패킷마다 쓰고(BasicProcessor::HandleFromClient), 로그인의 결말에서 한 번씩 다시 센다 -- 실패 응답(LoginProcessor::OnLoginFailure)과
    // 인증 확정 직전(LoginProcessor::OnPlayerLoaded, DB 레인). TIMER 레인이 전원을 훑으며 읽는다(TimerProcessor::OnKeepAliveTick).
    //
    // **인증 확정에서는 인증 플래그보다 먼저 쓴다**(리뷰 C1-02). 플래그를 acquire 로 본 TIMER 는 SetAuthenticated 의 release 앞에 쓴 이 값도
    // 같이 본다 -- 순서가 반대면 DB 가 느린 로그인에서 "인증은 됐는데 마지막 수신은 로그인 패킷 시각"인 순간을 TIMER 가 보고 방금 들어온 사람을
    // 끊는다. 그래서 TIMER 는 인증 플래그를 이 값보다 먼저 읽는다.
    // ②에 둔 이유: 훑기를 그 사람 레인으로 보내면 검사 주기마다 접속자 수만큼 메시지가 생긴다. 낡은 값을 봐도 되는 자리다 --
    // TIMER 는 "끊을 후보"만 고르고, 실제 끊기 전에 그 사람 레인이 같은 판정을 다시 한다(BasicProcessor::OnKeepAliveExpired).
    [[nodiscard]] std::chrono::steady_clock::time_point GetLastReceive() const noexcept
    {
        return std::chrono::steady_clock::time_point{
            std::chrono::steady_clock::duration{_lastReceive.load(std::memory_order_relaxed)}};
    }
    void TouchReceive(const std::chrono::steady_clock::time_point now) noexcept
    {
        _lastReceive.store(now.time_since_epoch().count(), std::memory_order_relaxed);
    }

    // **Gateway 에 끊기를 이미 지시했다.** 지시와 함께 세운다: 무패킷 시간 초과는 그 사람 레인(BasicProcessor::OnKeepAliveExpired), 같은 계정의
    // 새 로그인이 이 접속을 밀어낼 때는 로그인 DB 레인(LoginProcessor::RefusePreviousConnection, 4차 리뷰 C1-01).
    // ②에 둔 이유(리뷰 C1-04): Gateway 가 닫아 접속 종료가 돌아오기 전까지 TIMER 가 매 검사 같은 사람을 다시 후보로 넣지 않게 TIMER 도 읽는다.
    // 한 번 서면 내려가지 않는다(그 접속은 닫힐 일만 남았다 -- 같은 계정이 다시 들어오면 새 객체다).
    [[nodiscard]] bool IsDisconnectRequested() const noexcept
    {
        return _disconnectRequested.load(std::memory_order_relaxed);
    }

    // 끊기 표시를 세우고 **내가 세웠으면 true**(5차 리뷰 C1-02). 지시를 보내는 두 곳(위)이 서로 다른 레인이라, "IsDisconnectRequested 가
    // 거짓이면 세우고 보낸다"처럼 읽기와 쓰기가 따로면 둘이 함께 거짓을 보고 지시가 두 번 갔다. 바꾸기 한 번(exchange)의 결과로 정하므로
    // 이긴 쪽 하나만 보낸다(PlayerManagerTest ConcurrentMarksHaveExactlyOneWinner). 이 값 하나만 보는 판정이라 relaxed 로 충분하다.
    [[nodiscard]] bool TryMarkDisconnectRequested() noexcept
    {
        return !_disconnectRequested.exchange(true, std::memory_order_relaxed);
    }

    // **존 입장 전송과 퇴장 판단을 한 줄로 세운다.** 로그인 확정 순간 주인이 clientSessionId 에서
    // playerId 로 바뀌어, 옛 주인의 레인에 들어 있던 접속 종료와 새 주인의 레인에서 도는 존 배정
    // (CompleteLogin)이 동시에 돌 수 있다. 둘 다 이 잠금을 쥐고 하면, 종료가 먼저면 배정이 퇴장
    // 중임을 보고 멈추고, 배정이 먼저면 종료가 그 존으로 퇴장을 보낸다(같은 링크라 입장 뒤에 도착).
    [[nodiscard]] std::unique_lock<std::mutex> LockZoneEntry()
    {
        return std::unique_lock(_zoneEntryMutex);
    }

    // ── ③ 그 사람 레인 전용 ─────────────────────────────────────────────────
    // **로그인 요청이 들어온 시점에 채워진다.** 인증 뒤 BASIC이 결과 패킷과 로그에 쓴다.
    // 로그인 도중의 DB 콜백은 이 값을 읽지 않고 요청 때 묶어 보낸 이름을 쓴다 --
    // 여기서 읽으면 같은 연결의 다음 요청이 덮어쓴 이름을 보게 된다.
    std::string playerName;

    // **로그인 한 건이 DB를 다녀오는 동안 켜져 있다.** 켜져 있으면 같은 연결의 다음 로그인을
    // 거절한다. 두 요청이 겹치면 앞 요청의 조회 결과에 뒤 요청의 이름이 섞여, 남의 이름으로
    // 계정을 만들거나 그 계정으로 인증될 수 있다.
    //
    // 세우는 곳(HandleLogin)과 내리는 곳(OnLoginFailure)이 모두 이 세션이 주인인 BASIC
    // 레인이라 원자값이 필요 없다. 성공하면 내리지 않는다 -- 그 뒤로는 인증 플래그가 막는다.
    bool loginInProgress{};


    // 그 계정의 직업. 콘텐츠 적재(usp_players_load ④)가 채우고(LoadFrom) 바뀌지 않는다. 로그인 결과와 입장 패킷에 실린다.
    // 적재는 인증 플래그보다 앞이라 ③처럼 맨몸이어도 된다(그 뒤로는 playerId 레인이 읽기만 한다).
    Common::ECharacterClass characterClass{Common::ECharacterClass::None};

    // **콘텐츠 하나 = 캐시 객체 하나.** 여기 멤버 목록이 곧 World 가 캐싱하는 콘텐츠
    // 목록이고, 적재/반영/핸드오프 싣기는 각 캐시가 자기 몫을 안다. 콘텐츠가 늘면
    // **여기 한 줄 + 그 파일 하나**이고 아래 세 함수는 위임 한 줄씩만 는다.
    MailCache mailCache;
    CurrencyCache currencyCache;
    ItemCache itemCache;
    LevelCache levelCache;   // 레벨·경험치. usp_players_load ④ 집합(직업과 같은 행)에서 적재한다

    // 로그인 때 읽어온 DB 결과를 각 캐시에 나눠 준다. **결과 집합의 순서가 usp_players_load 의
    // SELECT 순서와 맺은 계약**이고, 그 계약을 아는 곳은 이 함수 하나다 -- SP 에 SELECT 를
    // 중간에 끼우면 여기만 고치면 된다.
    //
    // **락 밖에서 불린다.** 아직 인증 플래그가 서기 전이라 이 객체를 보는 다른 레인이 없고,
    // 플래그의 release 가 여기 채운 값까지 함께 공개한다(SetAuthenticated 주석).
    [[nodiscard]] bool LoadFrom(const Core::DbResult& dbResult);

    // 존 입장 패킷에 **이 사람에게 속한 것**을 담는다. 신규 입장과 핸드오프가 같은 패킷을
    // 쓰므로 채우는 자리도 여기 하나다.
    //
    // **어디로 어느 좌표에 넣을지는 담지 않는다**(zoneId/x/y). 그건 이 사람의 성질이 아니라
    // 부르는 쪽의 판단이라, 호출부가 head에 직접 적는다.
    //
    // 캐시를 다시 실어 보내지 않으면 전입한 존이 빈 우편함·빈 지갑으로 시작해서, 존 경계를
    // 넘을 때마다 그 사람의 우편이 사라진다.
    void OutEnterZone(Common::W2ZEnterZone& packet) const;

    // 스트림의 태스크 전부가 이 캐시와 아귀가 맞는지 본다. **하나라도 어긋나면 false 이고,
    // 그때는 스트림 전체를 버린다** -- 태스크 단위로 버리면 존이 통째로 적용한 트랜잭션이
    // World 에만 반쪽으로 남는다.
    //
    // 반영을 시작하기 전에 답이 나와야 해서 Apply 와 두 패스로 갈린다.
    // 그래서 태스크 본문(Common::ReadTask)을 Verify 와 Apply 에서 한 번씩, 두 번 읽는다(우편이면 문자열 할당도 두 번).
    // 감수한 비용이다 -- 읽은 값을 넘기려면 캐시 함수 모양과 종류별 분기가 늘어난다. 측정에서 비용이 보이면 그때 고친다.
    // 거절은 일어나면 안 되는 일(버그 신호)이라 Error 한 줄에 Reason 과 함께 태스크 New·Prev·캐시 값을 싣는다(Mismatch 일 때, DescribeForLog).
    [[nodiscard]] bool VerifyUnitOfWork(const Common::Z2WUnitOfWorkStream& stream) const;

    // 존이 올린 UnitOfWork 하나를 **이 객체(메모리)와 DB 양쪽에** 반영한다.
    //
    // **순서가 곧 규약이다**: 메모리를 먼저 바꾸고 같은 변경을 SP 커맨드로 commands에 적는다.
    // 메모리가 권위이고 DB는 그 뒤를 따라간다(DB 실패는 되돌리지 않는다 --
    // DbProcessor의 Fire-and-Forget). 반대로 하면 DB에만 있고 캐시에 없는 값이 생기고,
    // 그 상태로 핸드오프하면 존이 그 변경을 모르는 채로 시작한다.
    //
    // **락이 없다.** owner = playerId 라 그 사람의 스트림은 한 레인에서 순서대로 돈다.
    //
    // commands는 **UnitOfWork 하나 = 트랜잭션 하나**라 호출부가 받아서 한 번에 DB 레인으로 넘긴다 --
    // 여기서 넘기면 태스크마다 트랜잭션이 하나씩 생긴다. 목록만 채우고 보내지 않으므로 DB 레인 없이
    // 테스트에서 그대로 부를 수 있다(WorldTests 가 이 목록을 실제 DB 에 실행한다).
    void ApplyUnitOfWork(const Common::Z2WUnitOfWorkStream& stream, std::vector<Core::DbCommand>& commands);

private:
    // usp_players_load 의 ④ 집합(직업). LoadFrom 이 마지막에 부른다.
    [[nodiscard]] bool LoadClassFrom(const Core::DbResultSet& rows);

    // Mismatch 로 거절한 태스크의 New·Prev·캐시 값(VerifyUnitOfWork 의 Error 한 줄용). 카테고리로 그 캐시의 DescribeForLog 를 부른다.
    [[nodiscard]] Common::TaskVerifyValues DescribeForLog(const Common::TaskRecord& task) const;

    std::atomic<Common::PlayerId::ValueType> _playerId{};
    std::atomic<uint64_t> _zoneKey{};
    std::atomic<bool> _authenticated{};
    std::atomic<bool> _leaving{};
    std::atomic<std::chrono::steady_clock::rep> _lastReceive{};
    std::atomic<bool> _disconnectRequested{};
    std::mutex _zoneEntryMutex;
};
