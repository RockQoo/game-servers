#include "pch.h"
#include "Data/GameData.h"

#include "Server/Core/Src/Base/CoreException.h"
#include "Server/Core/Src/Base/CsvFile.h"

namespace
{
    [[noreturn]] void Fail(std::string message)
    {
        throw Core::CoreException(Core::ECoreErrorCode::InvalidArgument, std::move(message));
    }
}

void ClassTable::OnLoaded(const Core::CsvFile& file)
{
    _specs.reserve(_rows.size());
    for (const auto [index, row] : std::views::enumerate(_rows))
    {
        if (row.key != Common::ClassKeyOf(row.id))
        {
            Fail(std::format("{} id {} 의 key 는 '{}' 여야 한다: '{}'", Where(static_cast<size_t>(index), "key"),
                             std::to_underlying(row.id), Common::ClassKeyOf(row.id), row.key));
        }
        _specs.push_back(ClassSpec{
            .classId = row.id,
            .maxHp = row.hp,
            .maxMp = row.maxMp,
            .hpRegen = row.hpRegen,
            .mpRegen = row.mpRegen,
            // 상한은 고스트 사거리 여유의 전제(Common::kMaxPlayerMoveSpeed 주석).
            .moveSpeed = row.moveSpeed,
        });
    }
    std::ranges::sort(_specs, {}, &ClassSpec::classId);

    // 코드의 직업이 전부 있어야 한다 -- 없으면 그 직업 계정이 들어올 때 수치를 고르지 못한다.
    for (const auto id : Common::kECharacterClassValues)
    {
        if (Common::IsPlayableClass(id) && !Find(id))
        {
            Fail(std::format("{} 직업 '{}'(id {}) 줄이 없다", file.Name(), Common::ClassKeyOf(id), std::to_underlying(id)));
        }
    }
}

// 전제: ref 검사 뒤라 기술 id 는 skills.csv 에 있다. 개수 상한은 생성 코드가 이미 봤다(maxCount).
void ClassTable::PostLoad(const GameData& data)
{
    for (const auto [rowIndex, row] : std::views::enumerate(_rows))
    {
        auto& spec = *std::ranges::find(_specs, row.id, &ClassSpec::classId);
        const auto line = static_cast<size_t>(rowIndex);
        size_t slot = 0;
        for (const auto id : row.basicSkills)
        {
            const auto* const skill = data.Get<Common::SkillSpec>(id);
            // 기본 공격은 대상에게 쓰는 기술이다. 자기 효과를 두면 기본 공격이 없어진다.
            if (skill->IsSelf())
            {
                Fail(std::format("{} 기본 공격은 자기 효과(self)일 수 없다: {}", Where(line, "basic_skills"), id));
            }
            spec.skills[slot++] = *skill;
        }
        for (const auto id : row.skills)
        {
            if (std::ranges::contains(row.basicSkills, id))
            {
                Fail(std::format("{} 기본 공격(basic_skills)에 있는 기술을 퀵슬롯에 또 두었다: {}", Where(line, "skills"),
                                 id));
            }
            spec.skills[slot++] = *data.Get<Common::SkillSpec>(id);
        }
        spec.basicSkillCount = static_cast<uint8_t>(row.basicSkills.size());
        spec.skillCount = static_cast<uint8_t>(slot);
    }
}
