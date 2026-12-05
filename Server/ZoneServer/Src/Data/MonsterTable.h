#pragma once

#include "Monster/MonsterAiComponent.h"

namespace Core
{
    class CsvFile;
}

class GameData;

// 몬스터 테이블 Data/monsters.csv. 서버와 클라이언트가 **같은 파일**을 읽는다(클라이언트는 id 로 이름·모델·키를 고른다).
//
//   종류마다 한 줄: id, 수치(hp·speed·aggro·leash), 공격(range·cooldown_ms·damage), 드롭(gold·drop_item), 행동(ai),
//   광역 기술(area_skill = skills.csv id, 0 = 없음)
//
// Load     : 줄마다 형식·범위, id 겹침, area_skill 열 형식.
// PostLoad : area_skill 이 skills.csv 에 있나, 있으면 그 수치를 채운다(boss 는 반드시 있어야 한다). 스폰과의 검사는 SpawnTable 쪽.
//
// 서버가 안 쓰는 열(key·name·model·height)은 읽지 않는다. 틀린 값은 던진다 -- 몬스터가 조용히 기본값으로 서 있는 것보다
// "monsters.csv:5 hp 0 은 1~100000 밖이다" 로 멈추는 편이 낫다. SpawnTable 과 MonsterSpawner 가 행의 주소를 들고 있으므로
// 읽은 뒤에는 늘리지 않는다(GameData 가 끝까지 들고 있다).
class MonsterTable final
{
public:
    void Load(const Core::CsvFile& file);
    void PostLoad(const GameData& data);

    [[nodiscard]] const MonsterSpec* Find(const Common::MonsterTemplateId id) const noexcept;
    [[nodiscard]] std::span<const MonsterSpec> All() const noexcept { return _monsters; }

private:
    // Load 가 읽은 area_skill 열(0 = 없음). PostLoad 가 수치로 바꾼다.
    struct AreaSkillRef
    {
        Common::MonsterTemplateId templateId{};
        std::string where;
        Common::SkillId id;
    };

    std::vector<MonsterSpec> _monsters;   // id 순서
    std::vector<AreaSkillRef> _areaSkillRefs;
};
