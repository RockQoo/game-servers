#pragma once

#include "Data/SkillTable.h"
#include "Player/ClassSpec.h"
#include "Player/LevelModel.h"

#include "Server/Core/Src/Base/CsvFile.h"

// 기본 플레이어(kTestClassSpec)는 직업 도입 전 수치(HP 100 -- csv 기사 150 과 다르다)이고, 원거리가 필요한 테스트는
// kTestMage(원거리 20·1000ms·12, 투사체 아님 -- csv 마력탄과 다르다)로 세운다. Player 생성자에 기본 인자가 없어 늘 하나를 넘긴다.
namespace TestSupport
{
    inline constexpr ClassSpec kTestClassSpec{};

    // 존 배치·몬스터를 쓰지 않는 테스트의 전역 표(아이템·NPC 는 생성기 기본값 = Shared/Data 와 같은 번호).
    inline constexpr std::string_view kTestZonesCsv = "id,column,row,size\n1,0,0,200\n";
    inline constexpr std::string_view kTestMonstersCsv =
        "id,hp,speed,aggro,leash,range,cooldown_ms,damage,gold,drop_item\n1,40,20,8,25,4,1200,4,3,\n";
    inline constexpr std::string_view kTestSpawnsCsv = "zone,monster,count\n";

    // skills.csv 의 knight_slash(1)·mage_bolt(4)와 같은 번호다.
    inline constexpr Common::SkillId kMeleeSkill = ClassSpec::kDefaultBasicAttack.id;
    inline constexpr Common::SkillId kRangedSkill{4};

    inline constexpr Common::SkillSpec kTestRangedAttack{
        .range = 20.0f, .cooldownMs = 1000, .damage = 12, .id = kRangedSkill, .maxTargets = 1};

    inline constexpr ClassSpec kTestMage{
        .classId = Common::ECharacterClass::Mage,
        .maxHp = 100,
        .moveSpeed = 30.0f,
        .skills = {kTestRangedAttack},
        .skillCount = 1,
    };

    [[nodiscard]] constexpr Common::SkillSpec TestSkillSpec(const Common::SkillId skill) noexcept
    {
        return skill == kMeleeSkill ? kTestClassSpec.BasicAttack() : kTestRangedAttack;
    }

    // Shared/Data/skills.csv 와 같은 줄들.
    inline constexpr std::string_view kTestSkillsCsv =
        "id,key,name,shape,origin,range,size,angle,width,cast_ms,cooldown_ms,damage,projectile_speed,max_targets,"
        "effect,duration_ms,hit_times_ms\n"
        "1,knight_slash,베기,single,target,5,0,0,0,0,600,20,0,1,none,0,0\n"
        "2,knight_cleave,휩쓸기,fan,self,6,7,120,0,300,4000,24,0,5,none,0,0\n"
        "3,knight_thrust,관통 찌르기,line,self,10,10,0,3,500,6000,30,0,4,none,0,0\n"
        "4,mage_bolt,마력탄,single,target,20,0,0,0,0,1000,15,40,1,none,0,0\n"
        "5,mage_flame,화염 폭발,circle,target,14,6,0,0,1000,6000,22,0,8,none,0,0\n"
        "6,mage_lance,번개 창,line,self,18,18,0,2.5,600,5000,18,0,6,none,0,0\n"
        "7,reflect_kill,반사 처치,self,self,0,0,0,0,0,30000,0,0,1,reflect_kill,15000,0\n"
        "20,boss_slam,땅 찍기,circle,self,0,8,0,0,1000,6000,25,0,16,none,0,0\n";

    inline constexpr Common::SkillId kReflectSkill{7};

    // 직업이 다 있어야 읽힌다(ClassTable::Load). 궁수는 기술 없이 기본 공격 하나.
    inline constexpr std::string_view kTestClassesCsv =
        "id,key,hp,move_speed,basic_skills,skills\n"
        "1,knight,150,30,1,2|3|7\n"
        "2,mage,90,27,4,5|6|7\n"
        "3,archer,110,30,6,\n";

    // 시전·범위·투사체 기술을 쓰는 테스트가 실제 표 수치로 선다.
    [[nodiscard]] inline const Common::SkillSpec& CsvSkill(const Common::SkillId id)
    {
        static const SkillTable s_table = []
        {
            SkillTable table;
            table.Load(Core::CsvFile::Parse(kTestSkillsCsv, "skills.csv"));
            return table;
        }();
        const auto* const found = s_table.Find(id);
        if (found == nullptr)
        {
            throw std::out_of_range("kTestSkillsCsv 에 없는 기술");
        }
        return *found;
    }

    // 기술만 위 classes.csv 의 네 개, HP·속도는 kTestClassSpec 그대로.
    [[nodiscard]] inline ClassSpec CsvClass(const Common::ECharacterClass id)
    {
        ClassSpec spec = kTestClassSpec;
        spec.classId = id;
        const uint8_t first = id == Common::ECharacterClass::Mage ? 4 : 1;
        for (const uint8_t slot : std::array<uint8_t, 3>{0, 1, 2})
        {
            spec.skills[slot] = CsvSkill(Common::SkillId{static_cast<uint8_t>(first + slot)});
        }
        spec.skills[3] = CsvSkill(kReflectSkill);
        spec.skillCount = 4;
        return spec;
    }
    // Shared/Data/levels.csv 와 같은 수치.
    inline constexpr std::array<LevelSpec, 10> kTestLevels{{
        {.level = 1, .expToNext = 100, .hpPct = 100, .attackPct = 100},
        {.level = 2, .expToNext = 200, .hpPct = 110, .attackPct = 105},
        {.level = 3, .expToNext = 350, .hpPct = 120, .attackPct = 110},
        {.level = 4, .expToNext = 550, .hpPct = 130, .attackPct = 115},
        {.level = 5, .expToNext = 800, .hpPct = 140, .attackPct = 120},
        {.level = 6, .expToNext = 1100, .hpPct = 150, .attackPct = 125},
        {.level = 7, .expToNext = 1500, .hpPct = 160, .attackPct = 130},
        {.level = 8, .expToNext = 2000, .hpPct = 170, .attackPct = 135},
        {.level = 9, .expToNext = 2600, .hpPct = 180, .attackPct = 140},
        {.level = 10, .expToNext = 0, .hpPct = 200, .attackPct = 150},
    }};

    [[nodiscard]] inline LevelModel TestLevel(const Common::LevelInfo start = Common::kStartLevel)
    {
        return LevelModel{start, kTestLevels};
    }
}
