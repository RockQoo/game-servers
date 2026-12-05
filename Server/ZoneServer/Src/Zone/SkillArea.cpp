#include "pch.h"
#include "Zone/SkillArea.h"

namespace
{
    constexpr float kDegToRad = std::numbers::pi_v<float> / 180.0f;

    // 점 p 에서 선분 a-b 까지의 거리.
    [[nodiscard]] float DistanceToSegment(const Common::Position p, const Common::Position a, const Common::Position b) noexcept
    {
        const float abX = b.x - a.x;
        const float abY = b.y - a.y;
        const float lengthSq = abX * abX + abY * abY;
        const float t = lengthSq > 0.0f ? std::clamp(((p.x - a.x) * abX + (p.y - a.y) * abY) / lengthSq, 0.0f, 1.0f) : 0.0f;
        return std::hypot(p.x - (a.x + abX * t), p.y - (a.y + abY * t));
    }
}

Common::Position SkillArea::AimWithinRange(const Common::SkillSpec& spec, const Common::Position caster, const Common::Position aim) noexcept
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

SkillArea SkillArea::For(const Common::SkillSpec& spec, const Common::Position caster, const Common::Position requestedAim) noexcept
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
        area.halfAngleRad = spec.angleDeg * 0.5f * kDegToRad;
        break;
    case Common::ESkillShape::Line:
        area.origin = caster;
        area.halfWidth = spec.width * 0.5f;
        break;
    case Common::ESkillShape::Single:
    case Common::ESkillShape::Self:
        // 한 대상·자기 효과 기술은 모양이 없다(Contains 는 쓰지 않는다). 대상 자리를 기준점으로 둔다.
        area.origin = aim;
        break;
    }
    return area;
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
    {
        if (distance > size + slack)
        {
            return false;
        }
        if (distance <= slack || halfAngleRad >= std::numbers::pi_v<float>)
        {
            return true;
        }
        // 방향과 이루는 각이 반각 이하면 안. 아니면 양쪽 변(꼭짓점에서 size 길이의 선분)까지 여유 안인지 본다.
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
        // 직사각형까지의 거리가 여유 이하면 안(모서리는 둥글다). 사방으로 같은 만큼 키워야 여유를 준 모양이 Reach() + 여유 안이다(리뷰 R3).
        const float along = dx * dirX + dy * dirY;     // 방향으로 얼마나 갔나
        const float across = dx * -dirY + dy * dirX;   // 옆으로 얼마나 비켰나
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
