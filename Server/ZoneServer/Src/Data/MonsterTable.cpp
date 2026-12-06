#include "pch.h"
#include "Data/MonsterTable.h"

#include "Server/Core/Src/Base/CoreException.h"
#include "Server/Core/Src/Base/CsvFile.h"

#include "Data/GameData.h"

namespace
{
    [[nodiscard]] EItemType ParseItem(const Core::CsvFile::Row& row)
    {
        const auto text = row.Text("drop_item");
        if (text.empty() || text == "None") { return EItemType::None; }
        if (text == "Feather") { return EItemType::Feather; }
        if (text == "Fur") { return EItemType::Fur; }
        if (text == "Claw") { return EItemType::Claw; }
        throw Core::CoreException(Core::ECoreErrorCode::InvalidArgument,
                                  std::format("{} 모르는 아이템: '{}'(None·Feather·Fur·Claw)", row.Where("drop_item"), text));
    }

    // ai 열. 없는 표(테스트·옛 파일)는 전부 melee 다.
    [[nodiscard]] EMonsterAi ParseAi(const Core::CsvFile& file, const Core::CsvFile::Row& row)
    {
        if (!file.HasColumn("ai"))
        {
            return EMonsterAi::Melee;
        }
        constexpr std::array<std::pair<std::string_view, EMonsterAi>, 7> kNames{{
            {"melee", EMonsterAi::Melee}, {"ranged", EMonsterAi::Ranged}, {"coward", EMonsterAi::Coward},
            {"pack", EMonsterAi::Pack}, {"patrol", EMonsterAi::Patrol}, {"boss", EMonsterAi::Boss},
            {"dummy", EMonsterAi::Dummy},
        }};
        const auto text = row.Text("ai");
        const auto found = std::ranges::find(kNames, text, &std::pair<std::string_view, EMonsterAi>::first);
        if (found == kNames.end())
        {
            throw Core::CoreException(Core::ECoreErrorCode::InvalidArgument,
                                      std::format("{} 모르는 ai: '{}'(melee·ranged·coward·pack·patrol·boss·dummy)", row.Where("ai"), text));
        }
        return found->second;
    }
}

void MonsterTable::Load(const Core::CsvFile& file)
{
    _monsters.reserve(file.Rows().size());
    for (const auto& row : file.Rows())
    {
        const MonsterSpec spec{
            .templateId = static_cast<Common::MonsterTemplateId>(row.Int("id", 1, 255)),
            .maxHp = static_cast<int32_t>(row.Int("hp", 1, 100'000)),
            .aggroRadius = row.Float("aggro", 0.0f, 100.0f),
            .leashRadius = row.Float("leash", 1.0f, 500.0f),
            .speed = row.Float("speed", 0.1f, 100.0f),
            .bite = Common::SkillSpec{row.Float("range", 0.5f, 100.0f), row.Int("cooldown_ms", 50, 60'000),
                                      static_cast<int32_t>(row.Int("damage", 0, 100'000))},
            .dropGold = static_cast<int32_t>(row.Int("gold", 0, 1'000'000)),
            .dropItem = ParseItem(row),
            .ai = ParseAi(file, row),
            // 열이 없는 옛 표는 0(경험치 없음).
            .exp = file.HasColumn("exp") ? static_cast<int32_t>(row.Int("exp", 0, 1'000'000)) : 0,
        };
        if (Find(spec.templateId))
        {
            throw Core::CoreException(Core::ECoreErrorCode::InvalidArgument,
                                      std::format("{} id {} 가 겹친다", row.Where("id"), spec.templateId));
        }
        _monsters.push_back(spec);
        // area_skill 열이 없는 표(테스트·옛 파일)는 광역 없음. boss 는 PostLoad 가 막는다.
        const Common::SkillId areaSkill{file.HasColumn("area_skill") ? static_cast<uint8_t>(row.Int("area_skill", 0, 254)) : uint8_t{0}};
        _areaSkillRefs.push_back(AreaSkillRef{spec.templateId, std::string(row.Where(file.HasColumn("area_skill") ? "area_skill" : "ai")), areaSkill});
    }
    std::ranges::sort(_monsters, {}, &MonsterSpec::templateId);
}

void MonsterTable::PostLoad(const GameData& data)
{
    for (const auto& ref : _areaSkillRefs)
    {
        auto& spec = *std::ranges::find(_monsters, ref.templateId, &MonsterSpec::templateId);
        if (!ref.id.IsValid())
        {
            if (spec.ai == EMonsterAi::Boss)
            {
                throw Core::CoreException(Core::ECoreErrorCode::InvalidArgument,
                                          std::format("{} boss 는 광역 기술(area_skill)이 있어야 한다", ref.where));
            }
            spec.areaSkill = Common::SkillSpec{};   // 없음(id 0)
            continue;
        }
        const auto* const skill = data.Get<Common::SkillSpec>(ref.id);
        if (!skill || skill->shape != Common::ESkillShape::Circle || skill->origin != Common::ESkillOrigin::Self)
        {
            throw Core::CoreException(Core::ECoreErrorCode::InvalidArgument,
                                      std::format("{} skills.csv 에 없거나 자기 둘레 원(circle+self)이 아니다: {}", ref.where, ref.id));
        }
        spec.areaSkill = *skill;
    }
    _areaSkillRefs.clear();
}

const MonsterSpec* MonsterTable::Find(const Common::MonsterTemplateId id) const noexcept
{
    const auto found = std::ranges::find(_monsters, id, &MonsterSpec::templateId);
    return found != _monsters.end() ? &*found : nullptr;
}
