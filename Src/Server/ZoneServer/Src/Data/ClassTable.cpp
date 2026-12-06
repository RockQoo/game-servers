#include "pch.h"
#include "Data/GameData.h"

#include "Server/Core/Src/Base/CoreException.h"
#include "Server/Core/Src/Base/CsvFile.h"

// classes.csv 의 사람 코드. 형식·범위, id 가 Common::ECharacterClass 에 있나, skills 목록(1~4개·겹침·형식), id 겹침,
// skills 가 skills.csv 에 있나(ref)는 생성된 코드다. 서버가 안 쓰는 열(name·model)은 읽지 않는다.

namespace
{
    [[noreturn]] void Fail(std::string message)
    {
        throw Core::CoreException(Core::ECoreErrorCode::InvalidArgument, std::move(message));
    }
}

// 표 안: key 가 코드의 직업 이름과 같은가, 코드의 직업이 전부 있나. 행으로 ClassSpec 을 만든다(기술 수치는 PostLoad).
void ClassTable::OnLoaded(const Core::CsvFile& file)
{
    _specs.reserve(_rows.size());
    for (const auto [index, row] : std::views::enumerate(_rows))
    {
        if (row.key != Common::ClassKeyOf(row.id))
        {
            Fail(std::format("{} id {} 의 key 는 '{}' 여야 한다: '{}'", Where(static_cast<size_t>(index), "key"), std::to_underlying(row.id),
                             Common::ClassKeyOf(row.id), row.key));
        }
        _specs.push_back(ClassSpec{
            .classId = row.id,
            .maxHp = row.hp,
            // 상한은 고스트 사거리 여유의 전제(Common::kMaxPlayerMoveSpeed 주석).
            .moveSpeed = row.moveSpeed,
        });
    }
    std::ranges::sort(_specs, {}, &ClassSpec::classId);

    // 코드의 직업이 전부 있어야 한다 -- 없으면 그 직업 계정이 들어올 때 수치를 고르지 못한다.
    for (const auto value : std::views::iota(uint8_t{1}, static_cast<uint8_t>(std::size(Common::kClassKeys))))
    {
        if (const auto id = static_cast<Common::ECharacterClass>(value); Common::IsPlayableClass(id) && !Find(id))
        {
            Fail(std::format("{} 직업 '{}'(id {}) 줄이 없다", file.Name(), Common::ClassKeyOf(id), value));
        }
    }
}

// 표 사이(ref 검사 뒤라 기술 id 는 skills.csv 에 있다): 기술 수치를 채운다. 첫 칸(기본 공격)은 자기 효과(self)일 수 없다.
void ClassTable::PostLoad(const GameData& data)
{
    for (const auto [rowIndex, row] : std::views::enumerate(_rows))
    {
        auto& spec = *std::ranges::find(_specs, row.id, &ClassSpec::classId);
        spec.skillCount = static_cast<uint8_t>(row.skills.size());
        for (const auto [index, id] : std::views::enumerate(row.skills))
        {
            const auto* const skill = data.Get<Common::SkillSpec>(id);
            // 첫 칸은 기본 공격(대상에게 쓰는 기술)이다. 자기 효과를 두면 기본 공격이 없어진다(리뷰 C1-05).
            if (index == 0 && skill->IsSelf())
            {
                Fail(std::format("{} 첫 기술(기본 공격)은 자기 효과(self)일 수 없다: {}", Where(static_cast<size_t>(rowIndex), "skills"), id));
            }
            spec.skills[static_cast<size_t>(index)] = *skill;
        }
    }
}
