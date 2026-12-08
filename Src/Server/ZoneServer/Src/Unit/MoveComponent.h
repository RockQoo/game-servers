#pragma once

#include "Player/PlayerContext.h"
#include "Unit/UnitComponent.h"

#include "Server/Common/Src/Packet/ClientPackets.h"

struct ZoneDef;

// 잠금인 이유: BASIC 이 이동 패킷을 검증·기록하고(거리 상한에 직전 요청 위치가 필요) TICK 이 확정·경계 판정한다.
// 존 틱 전용으로 몰면 잠금은 없지만 검증이 틱으로 들어가 이동이 폭주할 때 틱 지연이 된다.
// 틱이 Self 인 이유: 요청 없는 틱이 대부분이라 읽기 잠금으로 거르고, 경계 신고는 쓰기 잠금을 놓은 뒤에 한다.
class MoveComponent final
{
public:
    static constexpr EUnitComponent kSlot = EUnitComponent::Move;
    static constexpr ETickMode kTickMode = ETickMode::Self;

    MoveComponent(const float x, const float y) noexcept
        : _x(x)
        , _y(y)
        , _requestedX(x)
        , _requestedY(y)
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

    // 검증과 기록이 한 잠금 안이다. 거절 로그는 호출부가 잠금을 놓은 뒤 남긴다.
    [[nodiscard]] bool TryRequestMove(const float x, const float y, const float maxStep) noexcept
    {
        const float dx = x - _requestedX;
        const float dy = y - _requestedY;
        if (!std::isfinite(x) || !std::isfinite(y) || dx * dx + dy * dy > maxStep * maxStep)
        {
            return false;
        }
        RequestMove(x, y);
        return true;
    }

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
};
