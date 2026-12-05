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

    [[nodiscard]] Common::ESkillShape ParseShape(const Core::CsvFile::Row& row)
    {
        const auto text = row.Text("shape");
        if (text == "single") { return Common::ESkillShape::Single; }
        if (text == "circle") { return Common::ESkillShape::Circle; }
        if (text == "fan") { return Common::ESkillShape::Fan; }
        if (text == "line") { return Common::ESkillShape::Line; }
        if (text == "self") { return Common::ESkillShape::Self; }
        Fail(std::format("{} 모르는 모양: '{}'(single·circle·fan·line·self)", row.Where("shape"), text));
    }

    [[nodiscard]] Common::ESkillOrigin ParseOrigin(const Core::CsvFile::Row& row)
    {
        const auto text = row.Text("origin");
        if (text == "self") { return Common::ESkillOrigin::Self; }
        if (text == "target") { return Common::ESkillOrigin::Target; }
        Fail(std::format("{} 모르는 중심: '{}'(self·target)", row.Where("origin"), text));
    }

    // effect 열(자기 효과 기술만). 열이 없는 표(테스트·옛 파일)는 전부 none 이다.
    [[nodiscard]] Common::ESkillEffect ParseEffect(const Core::CsvFile& file, const Core::CsvFile::Row& row)
    {
        if (!file.HasColumn("effect"))
        {
            return Common::ESkillEffect::None;
        }
        const auto text = row.Text("effect");
        if (text.empty() || text == "none") { return Common::ESkillEffect::None; }
        if (text == "reflect_kill") { return Common::ESkillEffect::ReflectKill; }
        Fail(std::format("{} 모르는 효과: '{}'(none·reflect_kill)", row.Where("effect"), text));
    }
}

std::string SkillTable::Validate(const Common::SkillSpec& spec)
{
    using enum Common::ESkillShape;
    switch (spec.shape)
    {
    case Self:
        // 자기에게 거는 효과. 대상·모양·피해·시전·투사체가 없고 효과와 지속 시간만 있다.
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
        if (spec.size != 0.0f || spec.angleDeg != 0.0f || spec.width != 0.0f) { return "size single 은 size·angle·width 가 0 이다"; }
        if (spec.maxTargets != 1) { return "max_targets single 은 1 이다"; }
        break;
    case Circle:
        if (spec.size <= 0.0f) { return "size circle 은 반지름이 있어야 한다"; }
        if (spec.origin == Common::ESkillOrigin::Self && spec.range != 0.0f) { return "range circle+self 는 대상이 없어 0 이다"; }
        if (spec.origin == Common::ESkillOrigin::Target && spec.range <= 0.0f) { return "range circle+target 은 사거리가 있어야 한다"; }
        if (spec.angleDeg != 0.0f || spec.width != 0.0f) { return "angle circle 은 angle·width 가 0 이다"; }
        break;
    case Fan:
    case Line:
        if (spec.origin != Common::ESkillOrigin::Self) { return "origin fan·line 은 self 다(시전자에서 대상 쪽)"; }
        if (spec.size <= 0.0f) { return "size fan·line 은 크기가 있어야 한다"; }
        // 조준한 대상이 모양 안에 있어야 "그 대상 쪽으로 휘둘렀는데 그 대상은 안 맞음"이 없다.
        if (spec.range <= 0.0f || spec.range > spec.size) { return "range fan·line 의 사거리는 0 보다 크고 size 이하다"; }
        if (spec.shape == Fan && (spec.angleDeg <= 0.0f || spec.angleDeg > 360.0f || spec.width != 0.0f))
        {
            return "angle fan 은 0 보다 크고 360 이하, width 는 0 이다";
        }
        if (spec.shape == Line && (spec.width <= 0.0f || spec.angleDeg != 0.0f)) { return "width line 은 폭이 있고 angle 은 0 이다"; }
        break;
    }
    if (spec.shape != Self && (spec.effect != Common::ESkillEffect::None || spec.durationMs != 0))
    {
        return "effect 효과·duration_ms 는 self 모양만 쓴다(none·0)";
    }
    if (spec.projectileSpeed > 0.0f && spec.shape != Single) { return "projectile_speed 투사체는 single 만(대상을 따라간다)"; }
    // 시전은 범위 기술만. 한 대상 시전은 끝날 때 대상을 다시 찾아 따라가게 되어 "조준은 시전 시작 때 고정"과 어긋난다(리뷰 C1-03).
    if (spec.castMs > 0 && spec.shape == Single) { return "cast_ms single 은 시전이 없다(0)"; }
    // 닿는 곳 상한 = 시야 한 칸 - 고스트 여유 - 지연 여유(Common::kMaxPlayerAttackRange 주석).
    if (spec.Reach() > Common::kMaxPlayerAttackRange)
    {
        return std::format("range 닿는 곳 {} 이 상한 {} 을 넘는다(single = range, circle+target = range + size, fan = size, "
                           "line = 끝 모서리 hypot(size, width / 2))",
                           spec.Reach(), Common::kMaxPlayerAttackRange);
    }
    return {};
}

void SkillTable::Load(const Core::CsvFile& file)
{
    _skills.reserve(file.Rows().size());
    for (const auto& row : file.Rows())
    {
        const Common::SkillSpec spec{
            .range = row.Float("range", 0.0f, 100.0f),
            .cooldownMs = row.Int("cooldown_ms", 50, 60'000),
            .damage = static_cast<int32_t>(row.Int("damage", 0, 100'000)),
            // 255 는 몬스터 기본 공격 예약값(Common::kMonsterAttackSkill).
            .id = Common::SkillId{static_cast<uint8_t>(row.Int("id", 1, Common::kMonsterAttackSkill.Value() - 1))},
            .shape = ParseShape(row),
            .origin = ParseOrigin(row),
            .size = row.Float("size", 0.0f, 100.0f),
            .angleDeg = row.Float("angle", 0.0f, 360.0f),
            .width = row.Float("width", 0.0f, 100.0f),
            .castMs = row.Int("cast_ms", 0, 10'000),
            .projectileSpeed = row.Float("projectile_speed", 0.0f, 1'000.0f),
            .maxTargets = static_cast<uint8_t>(row.Int("max_targets", 1, 16)),
            .effect = ParseEffect(file, row),
            .durationMs = file.HasColumn("duration_ms") ? row.Int("duration_ms", 0, 600'000) : 0,
        };
        if (const auto reason = Validate(spec); !reason.empty())
        {
            // 이유의 첫 낱말이 열 이름이다("range ..."). 그 열 자리를 가리킨다.
            const auto column = reason.substr(0, reason.find(' '));
            Fail(std::format("{} {}", row.Where(column), reason.substr(column.size() + 1)));
        }
        if (Find(spec.id))
        {
            Fail(std::format("{} id {} 가 겹친다", row.Where("id"), spec.id));
        }
        _skills.push_back(spec);
    }
    std::ranges::sort(_skills, {}, &Common::SkillSpec::id);
}

const Common::SkillSpec* SkillTable::Find(const Common::SkillId id) const noexcept
{
    const auto found = std::ranges::find(_skills, id, &Common::SkillSpec::id);
    return found != _skills.end() ? &*found : nullptr;
}
