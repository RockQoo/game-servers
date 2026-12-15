#pragma once

#include "App/ZoneDef.h"

#include "Server/Common/Gen/ClientZone.h"
#include "Server/Common/Gen/Move.h"

// 플레이어 이동 요청의 검사를 한 곳에 모은다. 검사를 늘리면 EMoveReject(Shared/Schema/move.yml) 값 하나와 Validate 의 한 단락을 더한다.
// 상태(예산·마지막 좌표)는 MoveComponent 가 들고 그 잠금 안에서 부른다. 몬스터 이동(AI)은 여기를 지나지 않는다.
class MoveValidator final
{
public:
    struct Input
    {
        bool isDead{};
        // 마지막으로 받아들인 요청 좌표(서버가 확정한 좌표가 아니다 -- MoveComponent 주석)
        Common::Position from;
        Common::Position to;
        // 지금 쓸 수 있는 이동 거리(MoveBudget::Refill 뒤)
        float budget{};
    };

    // 통과하면 이동 거리(예산에서 깎을 양)를 돌려준다.
    [[nodiscard]] static std::expected<float, Common::EMoveReject> Validate(const Input& input,
                                                                            const ZoneLimits& limits) noexcept;
};

// 시간이 지나면 쌓이고 움직이면 깎이는 이동 거리. 시각은 서버가 받은 시각이다(패킷에 클라이언트 시각이 없다).
// 상한이 있어야 오래 서 있던 사람이 모아 둔 예산으로 순간이동하지 못하고, 상한이 클수록 지연으로 몰려 온 이동을 더 받아 준다.
class MoveBudget final
{
public:
    using Clock = std::chrono::steady_clock;

    // 첫 호출은 가득 채운다: 입장·존 이동 직후 몰려 온 이동을 거절하지 않게.
    void Refill(const Clock::time_point now, const float moveSpeed, const ZoneLimits& limits) noexcept
    {
        const float rate = moveSpeed * limits.moveSpeedTolerance;
        const float cap = rate * limits.moveBudgetMaxSec;
        if (_refilledAt == Clock::time_point{})
        {
            _distance = cap;
            _refilledAt = now;
            return;
        }
        if (now <= _refilledAt)
        {
            return;
        }
        const float elapsedSec = std::chrono::duration<float>(now - _refilledAt).count();
        _distance = std::min(cap, _distance + rate * elapsedSec);
        _refilledAt = now;
    }

    void Spend(const float distance) noexcept { _distance = std::max(0.0f, _distance - distance); }

    [[nodiscard]] float Available() const noexcept { return _distance; }

private:
    float _distance{};
    Clock::time_point _refilledAt{};
};

[[nodiscard]] constexpr std::string_view ToString(const Common::EMoveReject reason) noexcept
{
    switch (reason)
    {
    case Common::EMoveReject::Dead:      return "Dead";
    case Common::EMoveReject::NotFinite: return "NotFinite";
    case Common::EMoveReject::TooFar:    return "TooFar";
    case Common::EMoveReject::TooFast:   return "TooFast";
    case Common::EMoveReject::OutOfWorld: return "OutOfWorld";
    case Common::EMoveReject::Knocked:   return "Knocked";
    case Common::EMoveReject::DodgeNotReady: return "DodgeNotReady";
    }
    return "Unknown";
}
