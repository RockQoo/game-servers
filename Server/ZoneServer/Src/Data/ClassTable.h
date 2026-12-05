#pragma once

#include "Player/ClassSpec.h"

namespace Core
{
    class CsvFile;
}

// 직업 테이블 Data/classes.csv. 서버와 클라이언트(ClassTable.cs)·StressBot 이 **같은 파일**을 읽는다.
//
//   직업마다 한 줄: id(= Common::ECharacterClass), key(knight·mage -- 코드의 직업 이름과 맞춰 본다), 수치(hp·move_speed),
//   기본 공격(attack = melee·ranged, attack_range·attack_cooldown_ms·attack_damage)
//
// Load : 줄마다 형식·범위, id 겹침, id 와 key 가 코드(Common::kClassKeys)와 맞나, 그리고 **코드의 직업이 전부 있나** --
//        DB 에 그 직업 계정이 있는데 줄이 없으면 입장 때 수치를 못 고르므로 기동 때 막는다. 다른 표를 보지 않으므로 PostLoad 가 없다.
//
// 서버가 안 쓰는 열(name·model)은 읽지 않는다. 틀린 값은 파일:줄과 함께 던진다(MonsterTable 과 같다).
class ClassTable final
{
public:
    void Load(const Core::CsvFile& file);

    [[nodiscard]] const ClassSpec* Find(const Common::ECharacterClass id) const noexcept;
    [[nodiscard]] std::span<const ClassSpec> All() const noexcept { return _classes; }

private:
    std::vector<ClassSpec> _classes;   // id 순서
};
