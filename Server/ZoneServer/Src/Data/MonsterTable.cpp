#include "pch.h"
#include "Data/MonsterTable.h"

#include "Server/Core/Src/Base/CoreException.h"
#include "Server/Core/Src/Base/CsvFile.h"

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
        };
        if (Find(spec.templateId))
        {
            throw Core::CoreException(Core::ECoreErrorCode::InvalidArgument,
                                      std::format("{} id {} 가 겹친다", row.Where("id"), spec.templateId));
        }
        _monsters.push_back(spec);
    }
    std::ranges::sort(_monsters, {}, &MonsterSpec::templateId);
}

const MonsterSpec* MonsterTable::Find(const Common::MonsterTemplateId id) const noexcept
{
    const auto found = std::ranges::find(_monsters, id, &MonsterSpec::templateId);
    return found != _monsters.end() ? &*found : nullptr;
}
