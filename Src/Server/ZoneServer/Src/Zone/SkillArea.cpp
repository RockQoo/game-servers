#include "pch.h"
#include "Zone/SkillArea.h"

namespace
{
    constexpr float kDegToRad = std::numbers::pi_v<float> / 180.0f;
    // 부채꼴은 조준 방향 양쪽으로 전체 각의 반씩 퍼진다.
    constexpr float kFanHalfAngleRatio = 0.5f;

    [[nodiscard]] float DistanceToSegment(const Common::Position p, const Common::Position a,
                                          const Common::Position b) noexcept
    {
        const float abX = b.x - a.x;
        const float abY = b.y - a.y;
        const float lengthSq = abX * abX + abY * abY;
        const float t = lengthSq > 0.0f ? std::clamp(((p.x - a.x) * abX + (p.y - a.y) * abY) / lengthSq, 0.0f, 1.0f)
                                        : 0.0f;
        return std::hypot(p.x - (a.x + abX * t), p.y - (a.y + abY * t));
    }
}

Common::Position SkillArea::AimWithinRange(const Common::SkillSpec& spec, const Common::Position caster,
                                           const Common::Position aim) noexcept
{
    const float dx = aim.x - caster.x;
    const float dy = aim.y - caster.y;
    const float length = std::hypot(dx, dy);
    if (length <= spec.range || length <= 0.0f)
    {
        return aim;
    }
    const float scale = spec.range / length;
    return Common::Position{caster.x + dx * scale, caster.y + dy * scale};
}

SkillArea SkillArea::For(const Common::SkillSpec& spec, const Common::Position caster,
                         const Common::Position requestedAim) noexcept
{
    SkillArea area{.shape = spec.shape, .size = spec.size};
    const auto aim = AimWithinRange(spec, caster, requestedAim);

    const float dx = aim.x - caster.x;
    const float dy = aim.y - caster.y;
    if (const float length = std::hypot(dx, dy); length > 0.0f)
    {
        area.dirX = dx / length;
        area.dirY = dy / length;
    }

    switch (spec.shape)
    {
    case Common::ESkillShape::Circle:
        area.origin = spec.origin == Common::ESkillOrigin::Target ? aim : caster;
        break;
    case Common::ESkillShape::Fan:
        area.origin = caster;
        area.halfAngleRad = spec.angleDeg * kFanHalfAngleRatio * kDegToRad;
        break;
    case Common::ESkillShape::Chain:
        // 첫 대상을 찾는 앞쪽 부채꼴(반지름 = 사거리). 다음 대상은 CombatResolver::FireChain 이 찾는다.
        area.shape = Common::ESkillShape::Fan;
        area.origin = caster;
        area.size = spec.range;
        area.halfAngleRad = spec.angleDeg * kFanHalfAngleRatio * kDegToRad;
        break;
    case Common::ESkillShape::Line:
        area.origin = caster;
        area.halfWidth = spec.width * Common::SkillSpec::kLineHalfWidthRatio;
        break;
    case Common::ESkillShape::Single:
    case Common::ESkillShape::Self:
        // 모양이 없다(Contains 는 쓰지 않는다).
        area.origin = aim;
        break;
    }
    return area;
}

SkillArea SkillArea::Rotated(const float radians) const noexcept
{
    auto rotated = *this;
    const float c = std::cos(radians);
    const float s = std::sin(radians);
    rotated.dirX = dirX * c - dirY * s;
    rotated.dirY = dirX * s + dirY * c;
    return rotated;
}

bool SkillArea::IsUnitDirection(const Common::Direction direction) noexcept
{
    if (!std::isfinite(direction.x) || !std::isfinite(direction.y))
    {
        return false;
    }
    return std::abs(std::hypot(direction.x, direction.y) - 1.0f) <= Common::kAimDirectionTolerance;
}

bool SkillArea::Contains(const Common::Position point, const float slack) const noexcept
{
    const float dx = point.x - origin.x;
    const float dy = point.y - origin.y;
    const float distance = std::hypot(dx, dy);

    switch (shape)
    {
    case Common::ESkillShape::Circle:
        return distance <= size + slack;

    case Common::ESkillShape::Fan:
    case Common::ESkillShape::Chain:
    {
        if (distance > size + slack)
        {
            return false;
        }
        if (distance <= slack || halfAngleRad >= std::numbers::pi_v<float>)
        {
            return true;
        }
        // 각 밖이면 양쪽 변(꼭짓점에서 size 길이의 선분)까지 여유 안인지 본다.
        const float cosAngle = (dx * dirX + dy * dirY) / distance;
        if (cosAngle >= std::cos(halfAngleRad))
        {
            return distance <= size + slack;
        }
        const float c = std::cos(halfAngleRad);
        const float s = std::sin(halfAngleRad);
        const Common::Position left{origin.x + (dirX * c - dirY * s) * size, origin.y + (dirX * s + dirY * c) * size};
        const Common::Position right{origin.x + (dirX * c + dirY * s) * size, origin.y + (-dirX * s + dirY * c) * size};
        return DistanceToSegment(point, origin, left) <= slack || DistanceToSegment(point, origin, right) <= slack;
    }

    case Common::ESkillShape::Line:
    {
        // 모서리를 둥글게(직사각형까지의 거리): 사방으로 같은 만큼 키워야 여유를 준 모양이 Reach() + 여유 안이다.
        // 방향으로 얼마나 갔나
        const float along = dx * dirX + dy * dirY;
        // 옆으로 얼마나 비켰나
        const float across = dx * -dirY + dy * dirX;
        const float outAlong = std::max({0.0f, -along, along - size});
        const float outAcross = std::max(0.0f, std::abs(across) - halfWidth);
        return std::hypot(outAlong, outAcross) <= slack;
    }

    case Common::ESkillShape::Single:
    case Common::ESkillShape::Self:
        return false;
    }
    return false;
}
