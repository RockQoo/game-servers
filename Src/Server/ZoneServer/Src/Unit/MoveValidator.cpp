#include "pch.h"
#include "Unit/MoveValidator.h"

std::expected<float, Common::EMoveReject> MoveValidator::Validate(const Input& input, const ZoneLimits& limits) noexcept
{
    if (input.isDead)
    {
        // 클라이언트도 막지만 서버가 권위다.
        return std::unexpected(Common::EMoveReject::Dead);
    }

    // NaN 은 경계 판정을 통과해 존 이동으로 번지고(std::clamp 도 NaN 을 돌려준다) 전원에게 팬아웃된다.
    if (!std::isfinite(input.to.x) || !std::isfinite(input.to.y))
    {
        return std::unexpected(Common::EMoveReject::NotFinite);
    }

    // 존 경계 너머는 막지 않는다(존 이동). 월드 밖은 받을 존이 없다.
    if (!limits.world.Contains(input.to.x, input.to.y))
    {
        return std::unexpected(Common::EMoveReject::OutOfWorld);
    }

    const float distance = std::hypot(input.to.x - input.from.x, input.to.y - input.from.y);
    if (distance > limits.maxMoveStep)
    {
        return std::unexpected(Common::EMoveReject::TooFar);
    }

    if (distance > input.budget)
    {
        return std::unexpected(Common::EMoveReject::TooFast);
    }

    return distance;
}
