#include "pch.h"
#include "Data/ClassTable.h"

#include "Server/Core/Src/Base/CoreException.h"
#include "Server/Core/Src/Base/CsvFile.h"

#include "Data/GameData.h"

namespace
{
    [[noreturn]] void Fail(std::string message)
    {
        throw Core::CoreException(Core::ECoreErrorCode::InvalidArgument, std::move(message));
    }

    // skills 열: skills.csv id 를 | 로 1~4개("1|2|3|7"). 형식만 본다 -- 그 id 가 표에 있는지는 PostLoad.
    [[nodiscard]] std::vector<Common::SkillId> ParseSkillIds(const Core::CsvFile::Row& row)
    {
        std::vector<Common::SkillId> ids;
        for (const auto part : row.Text("skills") | std::views::split('|'))
        {
            const std::string_view text(part.begin(), part.end());
            int32_t value = 0;
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
            if (error != std::errc{} || end != text.data() + text.size() || value < 1 || value > 254)
            {
                Fail(std::format("{} 기술 id 가 아니다: '{}'(1~254 를 | 로 구분)", row.Where("skills"), text));
            }
            const Common::SkillId id{static_cast<uint8_t>(value)};
            if (std::ranges::contains(ids, id))
            {
                Fail(std::format("{} 기술 {} 가 두 번 있다", row.Where("skills"), value));
            }
            ids.push_back(id);
        }
        if (ids.empty() || ids.size() > Common::kMaxClassSkills)
        {
            Fail(std::format("{} 기술은 1~{}개다: {}개", row.Where("skills"), Common::kMaxClassSkills, ids.size()));
        }
        return ids;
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
        };
        if (Find(spec.classId))
        {
            Fail(std::format("{} id {} 가 겹친다", row.Where("id"), std::to_underlying(spec.classId)));
        }
        _classes.push_back(spec);
        _skillRefs.push_back(SkillRefs{spec.classId, row.Where("skills"), ParseSkillIds(row)});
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

void ClassTable::PostLoad(const GameData& data)
{
    for (const auto& refs : _skillRefs)
    {
        auto& spec = *std::ranges::find(_classes, refs.classId, &ClassSpec::classId);
        spec.skillCount = static_cast<uint8_t>(refs.ids.size());
        for (const auto [index, id] : std::views::enumerate(refs.ids))
        {
            const auto* const skill = data.Get<Common::SkillSpec>(id);
            if (!skill)
            {
                Fail(std::format("{} skills.csv 에 없는 기술 {}", refs.where, id));
            }
            // 첫 칸은 기본 공격(대상에게 쓰는 기술)이다. 자기 효과를 두면 기본 공격이 없어진다(리뷰 C1-05).
            if (index == 0 && skill->IsSelf())
            {
                Fail(std::format("{} 첫 기술(기본 공격)은 자기 효과(self)일 수 없다: {}", refs.where, id));
            }
            spec.skills[static_cast<size_t>(index)] = *skill;
        }
    }
    _skillRefs.clear();
}

const ClassSpec* ClassTable::Find(const Common::ECharacterClass id) const noexcept
{
    const auto found = std::ranges::find(_classes, id, &ClassSpec::classId);
    return found != _classes.end() ? &*found : nullptr;
}
