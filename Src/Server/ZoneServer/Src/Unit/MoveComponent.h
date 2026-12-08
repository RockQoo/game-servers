#pragma once

#include "Player/PlayerContext.h"
#include "Unit/MoveValidator.h"
#include "Unit/UnitComponent.h"

#include "Server/Common/Src/Packet/ClientPackets.h"

// 잠금인 이유: BASIC 이 이동 패킷을 검증·기록하고(마지막 요청 좌표·이동 예산이 필요) TICK 이 확정·경계 판정한다.
// 존 틱 전용으로 몰면 잠금은 없지만 검증이 틱으로 들어가 이동이 폭주할 때 틱 지연이 된다.
// 틱이 Self 인 이유: 요청 없는 틱이 대부분이라 읽기 잠금으로 거르고, 경계 신고는 쓰기 잠금을 놓은 뒤에 한다.
class MoveComponent final
{
public:
    static constexpr EUnitComponent kSlot = EUnitComponent::Move;
    static constexpr ETickMode kTickMode = ETickMode::Self;

    using Clock = std::chrono::steady_clock;

    // 같은 사람의 거절 로그는 이 간격에 한 줄만 남긴다(그 사이 수는 다음 줄의 Suppressed).
    static constexpr auto kRejectLogInterval = std::chrono::seconds{1};

    // 보정을 보낸 뒤 이만큼은 거절되는 이동을 조용히 버린다(세지도 다시 보정하지도 않는다): 보정은 RTT 뒤에 닿아 그 사이
    // 클라이언트가 예측 위치에서 보낸 이동이 같은 사건으로 줄줄이 거절된다. 통과하는 이동(보정 좌표에서 다시 걸음)이 오면 바로 끝난다.
    // RTT 가 이보다 길면 보정이 한 번 더 나간다(사람당 초당 한 번). 재현: MoveRequestTest.CorrectionArrivingAnRttLaterIsCountedOnce
    static constexpr auto kCorrectionWait = std::chrono::seconds{1};

    MoveComponent(const float x, const float y) noexcept
        : _x(x)
        , _y(y)
        , _requestedX(x)
        , _requestedY(y)
        , _accepted{x, y}
    {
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
        bool dead{};          // 전투 칸 값. 이 칸 잠금 안에서 전투 칸을 잡지 않으려고 부르는 쪽이 먼저 읽어 넘긴다
        float moveSpeed{};    // 직업 이동 속도
        Clock::time_point now;   // 존이 받은 시각(PlayerContext::receivedAt)
    };

    struct MoveRejection
    {
        Common::EMoveReject reason{};
        Common::Position correctTo;   // 마지막으로 받아들인 요청 좌표(Z2CMoveCorrect)
        uint32_t rejects{};           // 접속 후 누적(Dead 제외)
        bool log{};                   // 이번 거절을 로그로 남길 차례다(kRejectLogInterval)
        uint32_t suppressed{};        // 지난 로그 뒤 남기지 않은 거절 수
        bool silent{};                // 보정·집계·로그 없이 버린다(Dead, kCorrectionWait 안)
    };

    // 검사(MoveValidator)·기록·거절 집계가 한 잠금 안이다. 보정 전송과 로그는 호출부가 잠금을 놓은 뒤에 한다.
    [[nodiscard]] std::expected<void, MoveRejection> TryRequestMove(const MoveRequest& request, const ZoneLimits& limits) noexcept;

    // 존을 옮겨도 이어서 센다(W2ZEnterZone::moveRejects). 전제: 입장 처리에서 AddUnit 전에 부른다.
    void RestoreRejects(const uint32_t rejects) noexcept { _rejects = rejects; }

    [[nodiscard]] uint32_t GetRejects() const noexcept { return _rejects; }

    struct RejectStats
    {
        uint32_t rejects{};      // 접속 후 누적
        uint32_t suppressed{};   // 마지막 로그 뒤 남기지 않은 수
    };
    [[nodiscard]] RejectStats GetRejectStats() const noexcept { return RejectStats{.rejects = _rejects, .suppressed = _rejectsSinceLog}; }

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

    // Zone::UpdateAoi 가 한 잠금으로 걷어간다. Far 표시는 farTick 일 때만 걷어 다음 Far 틱까지 남긴다(Far 는 몇 틱에 한 번).
    struct MovedState
    {
        Common::Position position;
        bool moved{};
        bool farMoved{};
    };
    [[nodiscard]] MovedState TakeMovedState(const bool farTick) noexcept
    {
        const bool moved = TakeMoved();
        const bool farMoved = farTick && TakeMovedForFar();
        return MovedState{.position = GetPosition(), .moved = moved, .farMoved = farMoved};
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
        _accepted = Common::Position{x, y};
        _correctedAt = {};
        CancelRequest();
        _moved = true;
        _movedForFar = true;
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

    // ── 아래 낱개 단계는 묶음 함수(ApplyRequestWithin·TakeMovedState) 안에서만 부른다: 밖에서 따로 부르면 한 묶음이어야 할
    // 단계가 다른 잠금으로 갈라진다(TakeMoved 와 TakeMovedForFar 사이에 다른 레인이 끼어든다).

    void ApplyRequest() noexcept
    {
        _x = _requestedX;
        _y = _requestedY;
        _hasRequest = false;
        _moved = true;
        _movedForFar = true;
    }

    [[nodiscard]] bool TakeMoved() noexcept { return std::exchange(_moved, false); }

    // Far 는 몇 틱에 한 번만 받아 따로 든다: 그 사이 멈춘 유닛의 마지막 위치도 다음 Far 틱에 한 번 나간다.
    [[nodiscard]] bool TakeMovedForFar() noexcept { return std::exchange(_movedForFar, false); }

    float _x{};
    float _y{};
    float _requestedX{};
    float _requestedY{};
    bool _hasRequest{false};
    bool _moved{false};
    bool _movedForFar{false};

    // 검사 기준은 _requested 가 아니라 이것이다: 틱이 경계 밖 요청을 지워도(CancelRequest) 클라이언트는 계속 앞으로 보내, 확정 좌표에서 재면
    // 같은 길을 틱마다 다시 깎아 존 이동 중 정상 이동이 TooFast 가 된다. 재현: MoveRequestTest.MovesWhileCrossingAreMeasuredFromTheLastAcceptedRequest
    Common::Position _accepted;
    MoveBudget _budget;
    uint32_t _rejects{};
    uint32_t _rejectsSinceLog{};
    Clock::time_point _rejectLoggedAt{};
    Clock::time_point _correctedAt{};   // 기다리는 보정이 없으면 기본값
};
