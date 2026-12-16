#pragma once

#include "Player/PlayerContext.h"
#include "Unit/MoveValidator.h"
#include "Unit/UnitComponent.h"

#include "Server/Common/Src/Packet/ZonePackets.h"

// 유닛이 들고 이동 칸을 잠그지 않고 읽는 사본(Unit::HasMoveMark·GetPositionUnlocked). 이동 칸이 잠금 안에서 원본을 바꿀 때마다 같이 맞춘다.
struct MoveMarks
{
    std::atomic<bool> hasMoved{false};
    std::atomic<Common::Position> position{};
};
static_assert(std::atomic<Common::Position>::is_always_lock_free);

// 잠금인 이유: BASIC 이 이동 패킷을 검증·기록하고(마지막 요청 좌표·이동 예산이 필요) TICK 이 확정·경계 판정한다.
// 존 틱 전용으로 몰면 잠금은 없지만 검증이 틱으로 들어가 이동이 폭주할 때 틱 지연이 된다.
// 틱이 Self 인 이유: 요청 없는 틱이 대부분이라 읽기 잠금으로 거르고, 경계 신고는 쓰기 잠금을 놓은 뒤에 한다.
class MoveComponent final
{
public:
    static constexpr EUnitComponent kSlot = EUnitComponent::Move;
    static constexpr ETickMode kTickMode = ETickMode::Self;

    using Clock = std::chrono::steady_clock;

    // 같은 사람의 거절 로그는 이 간격에 한 줄만 남긴다(그 사이 수는 다음 줄의 Suppressed). 보정 기다림(kCorrectionWait)과 같은
    // 1초라 사건마다 보정이 하나면 Suppressed 는 보통 0 이다. 기다림 중 버린 이동 수는 Dropped 로 따로 남는다.
    static constexpr auto kRejectLogInterval = std::chrono::seconds{1};

    // 보정을 보낸 뒤 기다림: 보정은 RTT 뒤에 닿아 그 사이 클라이언트가 예측 위치에서 보낸 이동이 같은 사건으로 줄줄이 온다.
    // 기다림은 보정 좌표 그대로의 이동(클라이언트·봇이 보정을 받자마자 되보낸다)으로만 끝난다: 예측 이동도 예산을 따라잡으면 통과해,
    // 보정 좌표 바로 옆이어도 그것으로 끝내면 늦게 닿은 보정이 클라이언트를 되돌리고 그 되보내기가 새 사건으로 다시 보정된다(앞뒤로 튐).
    // 그 밖의 이동은 이만큼 조용히 버리고(Dropped), 지나도 보정 좌표로 돌아오지 않으면 보정을 한 번 더 보낸다(누적도 1).
    static constexpr auto kCorrectionWait = std::chrono::seconds{1};

    // 보정 좌표는 float 그대로 돌아와 거리는 0 이다. 이 여유는 부동소수 오차 몫일 뿐이다(걸음으로 보지 않는다).
    static constexpr float kCorrectionEchoEpsilon = 1e-3f;

    MoveComponent(const float x, const float y, MoveMarks& marks) noexcept
        : _x(x)
        , _y(y)
        , _requestedX(x)
        , _requestedY(y)
        , _accepted{x, y}
        , _marks(marks)
    {
        SyncPositionMark();
    }

    static void RegisterHandlers(PlayerPacketDispatcher& packetDispatcher);

    static void Tick(Core::RwLocked<MoveComponent>& self, Unit& owner, const UnitTickContext& context);

    [[nodiscard]] Common::Position GetPosition() const noexcept { return Common::Position{_x, _y}; }

    // 실제 위치는 다음 틱이 확정한다.
    void RequestMove(const float x, const float y) noexcept
    {
        _requestedX = x;
        _requestedY = y;
        _hasRequest = true;
    }

    struct MoveRequest
    {
        Common::Position to;
        // 전투 칸 값. 이 칸 잠금 안에서 전투 칸을 잡지 않으려고 부르는 쪽이 먼저 읽어 넘긴다
        bool isDead{};
        // 직업 이동 속도
        float moveSpeed{};
        // 존이 받은 시각(PlayerContext::receivedAt)
        Clock::time_point now;
    };

    struct MoveRejection
    {
        Common::EMoveReject reason{};
        // 마지막으로 받아들인 요청 좌표(Z2CMoveCorrect)
        Common::Position correctTo;
        // 접속 후 누적(Dead 제외)
        uint32_t rejects{};
        // 이번 거절을 로그로 남길 차례다(kRejectLogInterval)
        bool shouldLog{};
        // 지난 로그 뒤 남기지 않은 거절 수
        uint32_t suppressed{};
        // 이 존에서 보정 기다림 중 버린 이동 수
        uint32_t dropped{};
        // 보정·누적·로그 없이 버린다(Dead, kCorrectionWait 안 -- 이것은 dropped 로만 센다)
        bool isSilent{};
    };

    // 검사(MoveValidator)·기록·거절 집계가 한 잠금 안이다. 보정 전송과 로그는 호출부가 잠금을 놓은 뒤에 한다.
    [[nodiscard]] std::expected<void, MoveRejection> TryRequestMove(const MoveRequest& request,
                                                                    const ZoneLimits& limits) noexcept;

    // 회피 이동: 이동 예산 대신 kDodgeDistance 까지. isReady = 전투 칸이 쿨다운을 보고 회피를 시작했나(CombatComponent::TryBeginDodge).
    [[nodiscard]] std::expected<void, MoveRejection> TryDodge(const MoveRequest& request, const bool isReady,
                                                              const ZoneLimits& limits) noexcept;

    // 서버가 옮긴다(넉백). 클라이언트가 이 좌표를 되보낼 때까지 그 전에 보낸 이동은 보정 기다림처럼 버린다(kCorrectionWait).
    void ForcePosition(const Common::Position to, const Clock::time_point now) noexcept
    {
        Teleport(to.x, to.y);
        _correctedAt = now;
        _correctionReason = Common::EMoveReject::Knocked;
    }

    // 존을 옮겨도 이어서 센다(W2ZEnterZone::moveRejects). 전제: 입장 처리에서 TryAddUnit 전에 부른다.
    void RestoreRejects(const uint32_t rejects) noexcept
    {
        _rejects = rejects;
        _carriedRejects = rejects;
    }

    [[nodiscard]] uint32_t GetRejects() const noexcept { return _rejects; }

    struct RejectStats
    {
        // 접속 후 누적(존 이동이면 새 존으로 넘긴다)
        uint32_t rejects{};
        // 그중 입장 때 넘겨받은 몫
        uint32_t carried{};
        // 마지막 로그 뒤 남기지 않은 수
        uint32_t suppressed{};
        // 이 존에서 보정 기다림 중 버린 이동 수(넘기지 않는다)
        uint32_t dropped{};

        // 존마다 이 값을 더하면 중복 없이 접속 후 전체다(존 이동 요청 뒤 떠난 존에서 나 새 존 누적에 빠진 몫도 들어 있다).
        [[nodiscard]] uint32_t InZone() const noexcept { return rejects - carried; }
        [[nodiscard]] bool HasZoneActivity() const noexcept { return InZone() > 0 || dropped > 0; }
    };
    [[nodiscard]] RejectStats GetRejectStats() const noexcept
    {
        return RejectStats{
            .rejects = _rejects, .carried = _carriedRejects, .suppressed = _rejectsSinceLog, .dropped = _dropped};
    }

    // 쓰러짐·부활: 받아들인 요청이 확정 전에 지워졌을 수 있다. 다음 이동은 서버 위치(부활 통지 좌표)에서 잰다.
    [[nodiscard]] Common::Position ResetToPosition() noexcept
    {
        CancelRequest();
        _accepted = GetPosition();
        _correctedAt = {};
        return _accepted;
    }

    [[nodiscard]] float GetBudgetForTest() const noexcept { return _budget.Available(); }

    // 요청 좌표가 bounds(이 존) 밖이면 확정하지 않고 취소한 뒤 그 좌표를 돌려준다(신고는 호출부가 잠금을 놓은 뒤).
    [[nodiscard]] std::optional<Common::Position> ApplyRequestWithin(const ZoneDef* bounds) noexcept;

    [[nodiscard]] bool HasRequest() const noexcept { return _hasRequest; }

    // Zone::UpdateAoi 가 한 잠금으로 걷어간다. Far 표시는 isFarTick 일 때만 걷어 다음 Far 틱까지 남긴다(Far 는 몇 틱에 한 번).
    struct MovedState
    {
        Common::Position position;
        bool hasMoved{};
        bool hasFarMoved{};
    };
    [[nodiscard]] MovedState TakeMovedState(const bool isFarTick) noexcept
    {
        const bool hasMoved = TryTakeMoved();
        const bool hasFarMoved = isFarTick && TryTakeMovedForFar();
        SyncMoveMark();
        return MovedState{.position = GetPosition(), .hasMoved = hasMoved, .hasFarMoved = hasFarMoved};
    }

    void CancelRequest() noexcept
    {
        _requestedX = _x;
        _requestedY = _y;
        _hasRequest = false;
    }

    void Teleport(const float x, const float y) noexcept
    {
        _x = x;
        _y = y;
        SyncPositionMark();
        _accepted = Common::Position{x, y};
        _correctedAt = {};
        CancelRequest();
        _hasMoved = true;
        _hasMovedForFar = true;
        SyncMoveMark();
    }

    // 고스트 상태 반영용: 같으면 이동 표시를 세우지 않는다.
    void TeleportIfChanged(const float x, const float y) noexcept
    {
        if (_x != x || _y != y)
        {
            Teleport(x, y);
        }
    }

private:
    static void HandleMove(const PlayerContext& context, const Common::C2ZMove& packet);
    static void HandleDodge(const PlayerContext& context, const Common::C2ZDodge& packet);
    static void SendRejection(const PlayerContext& context, const MoveRejection& rejection,
                              const Common::Position requested, const std::string_view what);

    // 거절 집계·보정 기다림(TryRequestMove·TryDodge 공용).
    [[nodiscard]] std::expected<void, MoveRejection> Reject(const Common::EMoveReject reason, const bool isWaiting,
                                                            const Clock::time_point now) noexcept;

    // ── 아래 낱개 단계는 묶음 함수(ApplyRequestWithin·TakeMovedState) 안에서만 부른다: 밖에서 따로 부르면 한 묶음이어야 할
    // 단계가 다른 잠금으로 갈라진다(TryTakeMoved 와 TryTakeMovedForFar 사이에 다른 레인이 끼어든다).

    void ApplyRequest() noexcept
    {
        _x = _requestedX;
        _y = _requestedY;
        SyncPositionMark();
        _hasRequest = false;
        _hasMoved = true;
        _hasMovedForFar = true;
        SyncMoveMark();
    }

    [[nodiscard]] bool TryTakeMoved() noexcept { return std::exchange(_hasMoved, false); }

    // Far 는 몇 틱에 한 번만 받아 따로 든다: 그 사이 멈춘 유닛의 마지막 위치도 다음 Far 틱에 한 번 나간다.
    [[nodiscard]] bool TryTakeMovedForFar() noexcept { return std::exchange(_hasMovedForFar, false); }

    // 이 칸 잠금 안에서만 바꾸므로 잠금을 쥔 쪽에게는 언제나 _hasMoved || _hasMovedForFar 와 같다.
    void SyncMoveMark() noexcept { _marks.hasMoved.store(_hasMoved || _hasMovedForFar, std::memory_order_release); }

    // _x·_y 를 바꾸는 곳마다 바로 뒤에 부른다.
    void SyncPositionMark() noexcept { _marks.position.store(GetPosition(), std::memory_order_release); }

    float _x{};
    float _y{};
    float _requestedX{};
    float _requestedY{};
    bool _hasRequest{false};
    bool _hasMoved{false};
    bool _hasMovedForFar{false};

    // 검사 기준은 _requested 가 아니라 이것이다: 틱이 경계 밖 요청을 지워도(CancelRequest) 클라이언트는 계속 앞으로
    // 보내, 확정 좌표에서 재면 같은 길을 틱마다 다시 깎아 존 이동 중 정상 이동이 TooFast 가 된다. 재현:
    // MoveRequestTest.MovesWhileCrossingAreMeasuredFromTheLastAcceptedRequest
    Common::Position _accepted;
    MoveBudget _budget;
    uint32_t _rejects{};
    uint32_t _carriedRejects{};
    uint32_t _rejectsSinceLog{};
    uint32_t _dropped{};
    Clock::time_point _rejectLoggedAt{};
    // 기다리는 보정이 없으면 기본값
    Clock::time_point _correctedAt{};
    // 기다림이 지나 다시 보낼 때의 이유
    Common::EMoveReject _correctionReason{};
    MoveMarks& _marks;
};
