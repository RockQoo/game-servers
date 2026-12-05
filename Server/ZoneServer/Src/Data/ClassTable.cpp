#include "pch.h"
#include "Data/ClassTable.h"

#include "Server/Core/Src/Base/CoreException.h"
#include "Server/Core/Src/Base/CsvFile.h"

namespace
{
    [[noreturn]] void Fail(std::string message)
    {
        throw Core::CoreException(Core::ECoreErrorCode::InvalidArgument, std::move(message));
    }

    // attack 열: 이 직업의 기본 공격이 어느 기술인가(와이어의 ESkill).
    [[nodiscard]] Common::ESkill ParseAttack(const Core::CsvFile::Row& row)
    {
        const auto text = row.Text("attack");
        if (text == "melee") { return Common::ESkill::Melee; }
        if (text == "ranged") { return Common::ESkill::Ranged; }
        Fail(std::format("{} 모르는 기본 공격: '{}'(melee·ranged)", row.Where("attack"), text));
    }
}

void ClassTable::Load(const Core::CsvFile& file)
{
    _classes.reserve(file.Rows().size());
    for (const auto& row : file.Rows())
    {
        const auto id = static_cast<Common::ECharacterClass>(row.Int("id", 1, 255));
        if (!Common::IsPlayableClass(id))
        {
            Fail(std::format("{} 코드에 없는 직업 id {}(Common::ECharacterClass 에 먼저 더한다)", row.Where("id"), std::to_underlying(id)));
        }
        if (const auto key = row.Text("key"); key != Common::ClassKeyOf(id))
        {
            Fail(std::format("{} id {} 의 key 는 '{}' 여야 한다: '{}'", row.Where("key"), std::to_underlying(id), Common::ClassKeyOf(id), key));
        }

        const ClassSpec spec{
            .classId = id,
            .maxHp = static_cast<int32_t>(row.Int("hp", 1, 100'000)),
            // 상한은 고스트 사거리 여유의 전제(Common::kMaxPlayerMoveSpeed 주석).
            .moveSpeed = row.Float("move_speed", 1.0f, Common::kMaxPlayerMoveSpeed),
            .attackSkill = ParseAttack(row),
            // 사거리 상한 = 시야 한 칸 - 고스트 여유(22). 경계 너머 대상을 맞혀도 공격자가 대상의 Near 안이다(Combat.h).
            .attack = Common::SkillSpec{row.Float("attack_range", 0.5f, Common::kMaxPlayerAttackRange),
                                        row.Int("attack_cooldown_ms", 50, 60'000),
                                        static_cast<int32_t>(row.Int("attack_damage", 0, 100'000))},
        };
        if (Find(spec.classId))
        {
            Fail(std::format("{} id {} 가 겹친다", row.Where("id"), std::to_underlying(spec.classId)));
        }
        _classes.push_back(spec);
    }
    std::ranges::sort(_classes, {}, &ClassSpec::classId);

    // 코드의 직업이 전부 있어야 한다 -- 없으면 그 직업 계정이 들어올 때 수치를 고르지 못한다.
    for (const auto value : std::views::iota(uint8_t{1}, static_cast<uint8_t>(std::size(Common::kClassKeys))))
    {
        if (const auto id = static_cast<Common::ECharacterClass>(value); Common::IsPlayableClass(id) && !Find(id))
        {
            Fail(std::format("{} 직업 '{}'(id {}) 줄이 없다", file.Name(), Common::ClassKeyOf(id), value));
        }
    }
}

const ClassSpec* ClassTable::Find(const Common::ECharacterClass id) const noexcept
{
    const auto found = std::ranges::find(_classes, id, &ClassSpec::classId);
    return found != _classes.end() ? &*found : nullptr;
}
