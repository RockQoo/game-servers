#include "pch.h"
#include "Data/SkillTable.h"

#include "Server/Core/Src/Base/CoreException.h"
#include "Server/Core/Src/Base/CsvFile.h"

namespace
{
    [[noreturn]] void Fail(std::string message)
    {
        throw Core::CoreException(Core::ECoreErrorCode::InvalidArgument, std::move(message));
    }

    // 부채꼴 전체 각의 상한(한 바퀴)
    constexpr float kMaxFanAngleDeg = 360.0f;
}

std::string ValidateSkill(const Common::SkillSpec& spec)
{
    using enum Common::ESkillShape;
    switch (spec.shape)
    {
    case Self:
        if (spec.effect == Common::ESkillEffect::None) { return "effect self 는 효과가 있어야 한다(reflect_kill)"; }
        if (spec.durationMs <= 0) { return "duration_ms self 는 지속 시간이 있어야 한다"; }
        if (spec.origin != Common::ESkillOrigin::Self) { return "origin self 모양은 self 다"; }
        if (spec.range != 0.0f || spec.size != 0.0f || spec.angleDeg != 0.0f || spec.width != 0.0f)
        {
            return "range self 는 range·size·angle·width 가 0 이다";
        }
        if (spec.damage != 0) { return "damage self 는 피해가 없다(0)"; }
        if (spec.castMs != 0) { return "cast_ms self 는 시전이 없다(0)"; }
        if (spec.maxTargets != 1) { return "max_targets self 는 1 이다"; }
        break;
    case Single:
        if (spec.origin != Common::ESkillOrigin::Target) { return "origin single 은 target 이다"; }
        if (spec.range <= 0.0f) { return "range single 은 사거리가 있어야 한다"; }
        if (spec.size != 0.0f || spec.angleDeg != 0.0f || spec.width != 0.0f)
        {
            return "size single 은 size·angle·width 가 0 이다";
        }
        if (spec.maxTargets != 1) { return "max_targets single 은 1 이다"; }
        break;
    case Circle:
        if (spec.size <= 0.0f) { return "size circle 은 반지름이 있어야 한다"; }
        if (spec.origin == Common::ESkillOrigin::Self && spec.range != 0.0f)
        {
            return "range circle+self 는 대상이 없어 0 이다";
        }
        if (spec.origin == Common::ESkillOrigin::Target && spec.range <= 0.0f)
        {
            return "range circle+target 은 사거리가 있어야 한다";
        }
        if (spec.angleDeg != 0.0f || spec.width != 0.0f) { return "angle circle 은 angle·width 가 0 이다"; }
        break;
    case Fan:
    case Line:
        if (spec.origin != Common::ESkillOrigin::Self) { return "origin fan·line 은 self 다(시전자에서 대상 쪽)"; }
        if (spec.size <= 0.0f) { return "size fan·line 은 크기가 있어야 한다"; }
        // 조준한 대상이 모양 안에 있어야 "그 대상 쪽으로 휘둘렀는데 그 대상은 안 맞음"이 없다.
        if (spec.range <= 0.0f || spec.range > spec.size) { return "range fan·line 의 사거리는 0 보다 크고 size 이하다"; }
        if (spec.shape == Fan && (spec.angleDeg <= 0.0f || spec.angleDeg > kMaxFanAngleDeg || spec.width != 0.0f))
        {
            return "angle fan 은 0 보다 크고 360 이하, width 는 0 이다";
        }
        if (spec.shape == Line && (spec.width <= 0.0f || spec.angleDeg != 0.0f))
        {
            return "width line 은 폭이 있고 angle 은 0 이다";
        }
        break;
    }
    if (spec.shape != Self && (spec.effect != Common::ESkillEffect::None || spec.durationMs != 0))
    {
        return "effect 효과·duration_ms 는 self 모양만 쓴다(none·0)";
    }
    if (spec.projectileSpeed > 0.0f && spec.shape != Single) { return "projectile_speed 투사체는 single 만(대상을 따라간다)"; }
    // 시전은 범위 기술만. 한 대상 시전은 끝날 때 대상을 다시 찾아 따라가게 되어 "조준은 시전 시작 때 고정"과 어긋난다.
    if (spec.castMs > 0 && spec.shape == Single) { return "cast_ms single 은 시전이 없다(0)"; }
    for (size_t index = 1; index < spec.HitCount(); ++index)
    {
        if (spec.HitTimeMs(index) <= spec.HitTimeMs(index - 1)) { return "hit_times_ms 타격 시각은 커지는 순서다"; }
    }
    if (spec.shape == Self && (spec.HitCount() != 1 || spec.HitTimeMs(0) != 0))
    {
        return "hit_times_ms self 는 타격이 없어 0 하나다";
    }
    // 닿는 곳 상한 = 시야 한 칸 - 고스트 여유 - 지연 여유(Common::kMaxPlayerAttackRange 주석).
    if (spec.Reach() > Common::kMaxPlayerAttackRange)
    {
        return std::format("range 닿는 곳 {} 이 상한 {} 을 넘는다(single = range, circle+target = range + size, fan = size, "
                           "line = 끝 모서리 hypot(size, width / 2))",
                           spec.Reach(), Common::kMaxPlayerAttackRange);
    }
    return {};
}

void SkillTable::OnLoaded(const Core::CsvFile&)
{
    _specs.reserve(_rows.size());
    for (const auto [index, row] : std::views::enumerate(_rows))
    {
        Common::SkillSpec spec{
            .range = row.range,
            .cooldownMs = row.cooldownMs,
            .damage = row.damage,
            .id = row.id,
            .shape = row.shape,
            .origin = row.origin,
            .size = row.size,
            .angleDeg = row.angleDeg,
            .width = row.width,
            .castMs = row.castMs,
            .projectileSpeed = row.projectileSpeed,
            .maxTargets = row.maxTargets,
            .effect = row.effect,
            .durationMs = row.durationMs,
            .mpCost = row.mpCost,
            .knockback = row.knockback,
        };
        // 개수 상한은 생성 코드가 이미 봤다(maxCount MaxSkillHits).
        std::ranges::copy(row.hitTimesMs, spec.hitTimesMs.begin());
        spec.hitCount = static_cast<uint8_t>(row.hitTimesMs.size());
        if (const auto reason = ValidateSkill(spec); !reason.empty())
        {
            // 이유의 첫 낱말이 열 이름이다(ValidateSkill).
            const auto column = reason.substr(0, reason.find(' '));
            Fail(std::format("{} {}", Where(static_cast<size_t>(index), column), reason.substr(column.size() + 1)));
        }
        _specs.push_back(spec);
    }
    std::ranges::sort(_specs, {}, &Common::SkillSpec::id);
}
