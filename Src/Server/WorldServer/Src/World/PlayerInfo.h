#pragma once

#include "Server/Core/Src/Db/DbCommand.h"
#include "World/CurrencyCache.h"
#include "World/ItemCache.h"
#include "World/LevelCache.h"
#include "World/MailCache.h"
#include "World/ZoneRegistry.h"

#include "Server/Common/Gen/ClientWorld.h"
#include "Server/Common/Src/CharacterClass.h"
#include "Server/Common/Src/Ids.h"
#include "Server/Common/Src/TaskKind.h"
#include "Server/Common/Src/Packet/ZoneLinkPackets.h"
#include "Server/Core/Src/Network/SessionId.h"
#include "Server/Core/Src/Network/Session.h"

// 그 사람의 유일한 보관처다: DB 왕복 같은 뒤 일은 주인(로그인 전 clientSessionId / 뒤 playerId)만 들고 다니다 여기서 되찾는다.
// 내용은 잠금이 아니라 어피니티(그 사람 메시지가 한 레인에서 순서대로 돈다)가 지켜 필드가 셋으로 갈린다:
//   ① 만들 때 확정(어느 레인이든 읽기 안전)  ② 남의 레인도 읽음(원자값, 아래 여섯뿐)  ③ 그 사람 레인 전용(맨몸)
// ②를 늘리지 않는 것이 핵심이다: 새 필드는 기본 ③, 남의 레인이 읽어야 하면 그 일을 그 사람 레인으로 보내는 쪽을 먼저 본다.
struct PlayerInfo
{
    // 접속 종료가 다른 레인에서 표를 지워도 꺼낸 쪽이 살아 있게 shared_ptr 로만 소유한다.
    using SPtr = std::shared_ptr<PlayerInfo>;

    // connectedAt 에 기본값을 두지 않는다: 시계 0점이 들어가면 실제 시계에서는 접속하자마자 시간 초과다.
    PlayerInfo(const Core::SessionId clientSessionId, const Core::Session::SPtr& gatewaySession,
               const std::chrono::steady_clock::time_point connectedAt)
        : clientSessionId(clientSessionId)
        , gatewaySession(gatewaySession)
        , _lastReceive(connectedAt.time_since_epoch().count())
    {
    }

    PlayerInfo(const PlayerInfo&) = delete;
    PlayerInfo& operator=(const PlayerInfo&) = delete;

    // ── ① 만들 때 확정 ──────────────────────────────────────────────────────
    // 표의 키와 같다. 목록으로 떠 넘길 때 주인을 잃지 않으려고 안에도 둔다.
    const Core::SessionId clientSessionId{};

    // 클라이언트 소켓이 아니라 게이트웨이 링크다.
    const Core::Session::SPtr gatewaySession;

    // ── ② 남의 레인도 읽는다 ────────────────────────────────────────────────
    // playerId 는 레인을 정하려고 링크 단계 레인(Gateway·존)이 읽고(BasicProcessor::OwnerOf), zoneId 는 존 링크 레인이 읽는다.
    // 낡은 값을 봐도 되는 자리라 relaxed 다(찢어진 값만 안 보면 된다).
    [[nodiscard]] Common::PlayerId GetPlayerId() const noexcept
    {
        return Common::PlayerId{_playerId.load(std::memory_order_relaxed)};
    }
    void SetPlayerId(const Common::PlayerId value) noexcept
    {
        _playerId.store(value.Value(), std::memory_order_relaxed);
    }

    // 존·채널을 한 원자값에 묶는다: 따로면 다른 레인이 있지도 않은 존·채널 조합을 볼 수 있다.
    [[nodiscard]] ZoneKey GetZoneKey() const noexcept
    {
        const auto packed = _zoneKey.load(std::memory_order_relaxed);
        return ZoneKey{Common::ZoneId{static_cast<Common::ZoneId::ValueType>(packed >> ZoneKey::kChannelBits)},
                       Common::ChannelId{static_cast<Common::ChannelId::ValueType>(packed & ZoneKey::kChannelMask)}};
    }
    [[nodiscard]] Common::ZoneId GetZoneId() const noexcept { return GetZoneKey().zoneId; }

    // 전제: 인원 수는 부르는 쪽(BasicProcessor::MoveToZone)이 같이 고친다.
    void SetZoneKey(const ZoneKey key) noexcept
    {
        _zoneKey.store((static_cast<uint64_t>(key.zoneId.Value()) << ZoneKey::kChannelBits) | key.channel.Value(),
                       std::memory_order_relaxed);
    }

    // 전제: 켜기 전에 캐시가 다 차 있어야 한다(켜지면 게임 패킷이 존으로 흐른다). release/acquire 라 플래그를 본 스레드는
    // 그 앞에 채운 캐시도 같이 본다.
    [[nodiscard]] bool IsAuthenticated() const noexcept
    {
        return _isAuthenticated.load(std::memory_order_acquire);
    }
    void SetAuthenticated() noexcept
    {
        _isAuthenticated.store(true, std::memory_order_release);
    }

    // 퇴장 완료를 기다리는 동안 캐시를 지우지 않아야 종료 직전 UnitOfWork 가 늦게 와도 반영된다.
    // 원자값인 이유: 존 링크 레인(RemoveZoneLink)·TIMER·로그인 DB 레인이 읽는다.
    [[nodiscard]] bool IsLeaving() const noexcept
    {
        return _isLeaving.load(std::memory_order_acquire);
    }
    void BeginLeaving() noexcept
    {
        _isLeaving.store(true, std::memory_order_release);
    }

    // 인증 확정에서는 인증 플래그보다 먼저 쓴다: 플래그를 acquire 로 본 TIMER 가 새 시각도 보게(반대면 DB 가 느린 로그인에서
    // 방금 들어온 사람을 로그인 패킷 시각으로 끊는다). 그래서 TIMER 는 인증 플래그를 이 값보다 먼저 읽는다.
    // ②인 이유: 훑기를 사람 레인으로 보내면 검사마다 접속자 수만큼 메시지가 생긴다. TIMER 는 후보만 고르고 사람 레인이 다시 본다.
    [[nodiscard]] std::chrono::steady_clock::time_point GetLastReceive() const noexcept
    {
        return std::chrono::steady_clock::time_point{
            std::chrono::steady_clock::duration{_lastReceive.load(std::memory_order_relaxed)}};
    }
    void TouchReceive(const std::chrono::steady_clock::time_point now) noexcept
    {
        _lastReceive.store(now.time_since_epoch().count(), std::memory_order_relaxed);
    }

    // ②인 이유: 접속 종료가 돌아오기 전까지 TIMER 가 같은 사람을 매번 다시 후보로 넣지 않게 TIMER 도 읽는다.
    // 한 번 서면 내려가지 않는다(같은 계정이 다시 들어오면 새 객체다).
    [[nodiscard]] bool IsDisconnectRequested() const noexcept
    {
        return _isDisconnectRequested.load(std::memory_order_relaxed);
    }

    // exchange 결과로 정한다: 세우는 두 곳(무패킷 시간 초과 BASIC·새 로그인 DB 레인)이 다른 레인이라 읽고 따로 쓰면 둘 다 보낸다.
    [[nodiscard]] bool TryMarkDisconnectRequested() noexcept
    {
        return !_isDisconnectRequested.exchange(true, std::memory_order_relaxed);
    }

    // 로그인 확정 때 주인이 바뀌어 옛 레인의 접속 종료와 새 레인의 존 배정(CompleteLogin)이 동시에 돌 수 있다. 이 잠금으로
    // 종료가 먼저면 배정이 멈추고, 배정이 먼저면 종료가 그 존으로 퇴장을 보낸다(같은 링크라 입장 뒤에 도착).
    [[nodiscard]] std::unique_lock<std::mutex> LockZoneEntry()
    {
        return std::unique_lock(_zoneEntryMutex);
    }

    // ── ③ 그 사람 레인 전용 ─────────────────────────────────────────────────
    // 로그인 도중의 DB 콜백은 이 값이 아니라 요청 때 묶어 보낸 이름을 쓴다: 같은 연결의 다음 요청이 덮어쓸 수 있다.
    std::string playerName;

    // 켜져 있으면 같은 연결의 다음 로그인을 거절한다: 겹치면 앞 요청의 조회 결과에 뒤 요청의 이름이 섞인다.
    // 성공하면 내리지 않는다(그 뒤로는 인증 플래그가 막는다).
    bool isLoginInProgress{};

    // 적재가 인증 플래그보다 앞이라 맨몸이어도 된다(그 뒤로는 playerId 레인이 읽기만 한다).
    Common::ECharacterClass characterClass{Common::ECharacterClass::None};

    // 서버 봇이 조종하는 접속인가. 직업처럼 인증 플래그 전(로그인 적재 콜백)에 정해 맨몸이고, 존 입장마다 실린다.
    Common::EBotKind botKind{Common::EBotKind::None};

    // 로그인 전 C2WDevBotProof 로 보인 값(같은 접속 레인에서만 쓴다). 로그인이 끝날 때 계정 이름과 함께 BotRegistry 에 대조한다.
    std::optional<Common::BotToken> devBotProof;

    // 로그인 전 이 접속이 보낸 틀린 오프라인 토큰 수(같은 접속 레인에서만 쓴다). LoginLimits::maxOfflineTokenFailures 를 넘으면 끊는다.
    uint32_t offlineTokenFailures{};

    // 접속 후 이동 거절 누적(존이 검사하고 존 이동 요청에 실어 올린다). 다음 존 입장에 실어 존을 옮겨도 이어서 센다. DB 에는 남기지 않는다.
    uint32_t moveRejects{};

    // 입장 때 더한 존 인원 카운터(MoveToZone·ReleaseZone 만 고친다, 부르는 배정·존 이동·접속 종료·퇴장 완료는 레인이 갈려 모두 LockZoneEntry 안).
    // 키가 아니라 카운터로 빼는 이유: 같은 존·채널에 새 연결이 서면(대기 올림·존 재시작) 키로 뺀 감소가 새 인원을 깎는다.
    ZonePopulation zonePopulation;

    // 퇴장 지시(W2ZLeaveZone)를 보낸 존 연결. 이 연결이 아직 그 키에 등록돼 있으면 진짜 퇴장 완료가 오므로 대신 만든 응답은 버린다.
    // 쓰기(접속 종료)와 읽기(퇴장 완료)가 다른 레인일 수 있어 둘 다 LockZoneEntry 안이다.
    Core::SessionId leaveZoneSessionId{};

    // 콘텐츠 하나 = 캐시 하나. 콘텐츠가 늘면 여기 한 줄 + 그 파일 하나, 아래 함수들은 위임 한 줄씩.
    MailCache mailCache;
    CurrencyCache currencyCache;
    ItemCache itemCache;
    LevelCache levelCache;

    // 결과 집합 순서가 usp_players_load 의 SELECT 순서와 맺은 계약이고, 그것을 아는 곳은 여기 하나다.
    // 잠금 없이 불러도 된다: 인증 플래그 전이라 다른 레인이 안 보고, 플래그의 release 가 채운 값까지 공개한다.
    [[nodiscard]] bool TryLoadFrom(const Core::DbResult& resultSets);

    // 이 사람에게 속한 것만 담는다: 어느 존·좌표로 넣을지(head)는 부르는 쪽이 적는다.
    // 캐시를 실어 보내지 않으면 전입한 존이 빈 우편함·지갑으로 시작한다.
    void OutEnterZone(Common::W2ZEnterZone& packet) const;

    // 하나라도 어긋나면 스트림 전체를 버린다: 태스크 단위로 버리면 존이 통째로 적용한 트랜잭션이 World 에 반쪽으로 남는다.
    // 반영 전에 답이 나와야 해서 Apply 와 두 패스이고 본문을 두 번 읽는다(감수한 비용, 측정에서 보이면 고친다).
    // 거절은 버그 신호라 Error 로 남긴다(재시도·보정으로 덮지 않는다).
    [[nodiscard]] bool IsUnitOfWorkValid(const Common::Z2WUnitOfWorkStream& stream) const;

    // 메모리가 먼저다: 메모리가 권위이고 DB 는 따라간다(DB 실패는 되돌리지 않는다). 반대면 DB 에만 있는 값이 생겨
    // 핸드오프한 존이 그 변경을 모른다. commands 는 부르는 쪽이 트랜잭션 하나로 보낸다(UnitOfWork 하나 = 트랜잭션 하나).
    // 보내지 않고 목록만 채운다(WorldTests 가 이 목록을 DB 에 직접 실행한다).
    void ApplyUnitOfWork(const Common::Z2WUnitOfWorkStream& stream, std::vector<Core::DbCommand>& commands);

private:
    [[nodiscard]] bool TryLoadClassFrom(const Core::DbResultSet& rows);

    [[nodiscard]] Common::TaskVerifyValues DescribeForLog(const Common::TaskRecord& task) const;

    // 카테고리로 캐시를 고르는 곳은 여기 하나다(콘텐츠를 늘리면 case 한 줄). 모르는 카테고리면 onUnknown.
    template <typename TSelf, typename TOnCache, typename TOnUnknown>
    decltype(auto) VisitCache(this TSelf& self, const Common::ETaskCategory category, TOnCache&& onCache,
                              TOnUnknown&& onUnknown)
    {
        switch (category)
        {
        case Common::ETaskCategory::Mail:     return onCache(self.mailCache);
        case Common::ETaskCategory::Currency: return onCache(self.currencyCache);
        case Common::ETaskCategory::Item:     return onCache(self.itemCache);
        case Common::ETaskCategory::Level:    return onCache(self.levelCache);
        default:                              return onUnknown();
        }
    }

    std::atomic<Common::PlayerId::ValueType> _playerId{};
    std::atomic<uint64_t> _zoneKey{};
    std::atomic<bool> _isAuthenticated{};
    std::atomic<bool> _isLeaving{};
    std::atomic<std::chrono::steady_clock::rep> _lastReceive{};
    std::atomic<bool> _isDisconnectRequested{};
    std::mutex _zoneEntryMutex;
};
