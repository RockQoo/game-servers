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

void MonsterTable::OnLoaded(const Core::CsvFile& file)
{
    // area_skill 열이 없는 표(테스트·옛 파일)는 광역 없음 -- 보스면 ai 열을 가리킨다.
    const std::string_view areaColumn = file.HasColumn("area_skill") ? "area_skill" : "ai";
    _specs.reserve(_rows.size());
    for (const auto [index, row] : std::views::enumerate(_rows))
    {
        if (!row.areaSkill.IsValid() && row.ai == EMonsterAi::Boss)
        {
            Fail(std::format("{} boss 는 광역 기술(area_skill)이 있어야 한다", Where(static_cast<size_t>(index), areaColumn)));
        }
        if (row.dropPick == EDropPick::Random && row.dropItem)
        {
            Fail(std::format("{} drop_pick 이 random 이면 drop_item 은 비운다(무작위로 고른다)",
                             Where(static_cast<size_t>(index), "drop_item")));
        }
        _specs.push_back(MonsterSpec{
            .templateId = row.id,
            .maxHp = row.hp,
            .aggroRadius = row.aggro,
            .leashRadius = row.leash,
            .speed = row.speed,
            .bite = Common::SkillSpec{row.range, row.cooldownMs, row.damage},
            // 없음(id 0). 있으면 PostLoad 가 채운다
            .areaSkill = Common::SkillSpec{},
            .dropGold = row.gold,
            .dropItem = row.dropItem.value_or(Common::kNoItem),
            .dropPick = row.dropPick,
            .dropChance = row.dropChance,
            .ai = row.ai,
            .exp = row.exp,
        });
    }
    std::ranges::sort(_specs, {}, &MonsterSpec::templateId);
}

// "있나"와 "모양(circle+self)"을 한 문구로 같이 보려고 yml 에 ref 를 걸지 않았다.
void MonsterTable::PostLoad(const GameData& data)
{
    for (const auto [index, row] : std::views::enumerate(_rows))
    {
        if (!row.areaSkill.IsValid())
        {
            continue;
        }
        const auto* const skill = data.Get<Common::SkillSpec>(row.areaSkill);
        if (!skill || skill->shape != Common::ESkillShape::Circle || skill->origin != Common::ESkillOrigin::Self)
        {
            Fail(std::format("{} skills.csv 에 없거나 자기 둘레 원(circle+self)이 아니다: {}",
                             Where(static_cast<size_t>(index), "area_skill"), row.areaSkill));
        }
        std::ranges::find(_specs, row.id, &MonsterSpec::templateId)->areaSkill = *skill;
    }
}
