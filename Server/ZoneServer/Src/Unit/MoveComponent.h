#pragma once

#include "Player/PlayerContext.h"
#include "Unit/UnitComponent.h"

#include "Server/Common/Src/Packet/ClientPackets.h"

struct ZoneDef;

// 유닛 하나의 위치 + 아직 반영되지 않은 이동 요청. 플레이어와 몬스터가 같이 쓴다.
//
// **두 레인이 함께 본다.**
//   플레이어 레인(BASIC) -- 이동 패킷 검증 + 요청 기록(거리 상한에 직전 위치가 필요하다)
//   존 틱(TICK)          -- 틱마다 요청을 실제 위치로 적분하고 경계를 판정. 몬스터는 자기 틱에서 바로 옮긴다
//
// 위치를 존 틱 전용으로 몰면 잠금은 없앨 수 있지만 검증이 틱으로 들어가고, 이동이 폭주할 때 그게 곧
// 틱 지연이 된다. 검증은 플레이어 레인이 흡수하는 쪽이 낫다.
//
// 틱은 Self 다 -- 요청이 없는 틱이 대부분이라 읽기 잠금으로 먼저 거르고, 경계를 넘었다는 신고는 쓰기 잠금을
// 놓은 뒤에 한다.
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

    // 이 컴포넌트가 받는 클라이언트 패킷을 표에 올린다. 기동 때 한 번.
    static void RegisterHandlers(PlayerPacketDispatcher& packetDispatcher);

    static void Tick(Core::RwLocked<MoveComponent>& self, Unit& owner, const UnitTickContext& context);

    [[nodiscard]] float GetX() const noexcept { return _x; }
    [[nodiscard]] float GetY() const noexcept { return _y; }

    // 위치를 같은 시점 값으로 한 번에(밖에서 move->GetPosition() 하면 잠금 한 번).
    [[nodiscard]] Common::Position GetPosition() const noexcept { return Common::Position{_x, _y}; }

    // 플레이어 레인이 검증을 마친 뒤 부른다. 실제 위치는 아직 바꾸지 않는다 -- 적분은 다음 틱이 한다.
    void RequestMove(const float x, const float y) noexcept
    {
        _requestedX = x;
        _requestedY = y;
        _hasRequest = true;
    }

    // 검증하고 통과하면 요청을 기록한다(HandleMove). 유한한 값이고 직전 요청에서 maxStep 안이어야 한다.
    // 거절이면 false -- 로그는 호출부가 잠금을 놓은 뒤 남긴다. 검증과 기록이 같은 잠금 안이다.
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

    // 틱이 부른다. 요청이 있으면 확정하는데, 요청 좌표가 bounds(이 존) 밖이면 확정하지 않고 취소한 뒤 그 좌표를 돌려준다
    // (경계를 넘었다는 신고는 호출부가 잠금을 놓은 뒤 한다). 요청이 없거나 확정했으면 nullopt. bounds 가 없으면 늘 확정한다.
    [[nodiscard]] std::optional<Common::Position> ApplyRequestWithin(const ZoneDef* bounds) noexcept;

    [[nodiscard]] bool HasRequest() const noexcept { return _hasRequest; }
    [[nodiscard]] float GetRequestedX() const noexcept { return _requestedX; }
    [[nodiscard]] float GetRequestedY() const noexcept { return _requestedY; }

    // 틱이 부른다. 요청을 위치로 확정하고 요청 플래그를 내린다.
    void ApplyRequest() noexcept
    {
        _x = _requestedX;
        _y = _requestedY;
        _hasRequest = false;
        _moved = true;
        _movedForFar = true;
    }

    // 마지막으로 걷어간 뒤 위치가 바뀌었는가. 걷어가면 내린다. 틱 끝(Zone::UpdateAoi)이 이걸로 이동 통지를 모은다.
    [[nodiscard]] bool TakeMoved() noexcept { return std::exchange(_moved, false); }

    // Far 관찰자에게 마지막으로 보낸 뒤 위치가 바뀌었는가. Far 는 몇 틱에 한 번만 받으므로 따로 든다 -- 그 사이에
    // 멈춘 유닛의 마지막 위치도 다음 Far 틱에 한 번 나간다.
    [[nodiscard]] bool TakeMovedForFar() noexcept { return std::exchange(_movedForFar, false); }

    // 틱 끝(Zone::UpdateAoi)이 한 번에 걷어가는 값. Far 표시는 farTick 일 때만 걷어간다(아니면 다음 Far 틱까지 남긴다).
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

    // 존 경계 밖으로 나가려던 요청을 취소한다(World 가 되돌려 보낼 때 등).
    void CancelRequest() noexcept
    {
        _requestedX = _x;
        _requestedY = _y;
        _hasRequest = false;
    }

    // 핸드오프로 다른 존에 들어갈 때, 몬스터가 한 걸음 옮길 때처럼 위치를 통째로 덮어쓴다.
    void Teleport(const float x, const float y) noexcept
    {
        _x = x;
        _y = y;
        CancelRequest();
        _moved = true;
        _movedForFar = true;
    }

    // 지금 위치와 다를 때만 Teleport 한다(고스트 상태 반영). 같으면 이동 표시를 세우지 않는다.
    void TeleportIfChanged(const float x, const float y) noexcept
    {
        if (_x != x || _y != y)
        {
            Teleport(x, y);
        }
    }

private:
    static void HandleMove(const PlayerContext& context, const Common::C2ZMove& packet);

    float _x{};
    float _y{};
    float _requestedX{};
    float _requestedY{};
    bool _hasRequest{false};
    bool _moved{false};
    bool _movedForFar{false};
};
