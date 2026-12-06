#include "pch.h"
#include "Data/GameData.h"

#include "Server/Core/Src/Base/CoreException.h"
#include "Server/Core/Src/Base/CsvFile.h"

// monsters.csv 의 사람 코드. 형식·범위·drop_item·ai(열이 없으면 melee)·area_skill·exp(열이 없으면 0)·id 겹침은 생성된 MonsterTable::Load.
// 서버가 안 쓰는 열(key·name·model·height)은 yml 에서 cpp: false 라 읽지 않는다.

namespace
{
    [[noreturn]] void Fail(std::string message)
    {
        throw Core::CoreException(Core::ECoreErrorCode::InvalidArgument, std::move(message));
    }
}

// 표 안: 보스는 광역 기술이 있어야 한다. 행으로 MonsterSpec 을 만든다(광역 기술 수치는 PostLoad 가 skills.csv 에서 채운다).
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
        _specs.push_back(MonsterSpec{
            .templateId = row.id,
            .maxHp = row.hp,
            .aggroRadius = row.aggro,
            .leashRadius = row.leash,
            .speed = row.speed,
            .bite = Common::SkillSpec{row.range, row.cooldownMs, row.damage},
            .areaSkill = Common::SkillSpec{},   // 없음(id 0). 있으면 PostLoad 가 채운다
            .dropGold = row.gold,
            .dropItem = row.dropItem,
            .ai = row.ai,
            .exp = row.exp,
        });
    }
    std::ranges::sort(_specs, {}, &MonsterSpec::templateId);
}

// 표 사이: area_skill 은 skills.csv 의 자기 둘레 원이어야 하고 그 줄 수치를 그대로 쓴다. "있나"와 "모양"을 한 문구로 같이 보므로
// yml 에 ref 를 걸지 않았다.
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
            Fail(std::format("{} skills.csv 에 없거나 자기 둘레 원(circle+self)이 아니다: {}", Where(static_cast<size_t>(index), "area_skill"),
                             row.areaSkill));
        }
        std::ranges::find(_specs, row.id, &MonsterSpec::templateId)->areaSkill = *skill;
    }
}
