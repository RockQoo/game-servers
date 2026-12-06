#pragma once

#include "Data/SkillTable.h"
#include "Player/ClassSpec.h"
#include "Player/LevelModel.h"

#include "Server/Core/Src/Base/CsvFile.h"

// 테스트의 직업·기술 수치. 기본 플레이어(kTestClassSpec)는 직업 도입 전 수치 그대로(HP 100, 근거리 5·600ms·20 -- csv 기사와 다르다)이고,
// 원거리가 필요한 테스트는 kTestMage 로 세운다(원거리 20·1000ms·12 -- 직업 도입 전 원거리 기술 값, 투사체 아님).
// Player 생성자에는 기본 인자가 없으므로 테스트도 이 중 하나를 명시해 넘긴다(TestPlayer.h 의 MakePlayer).
namespace TestSupport
{
    inline constexpr ClassSpec kTestClassSpec{};

    // 판정(CombatResolver::Request)을 직접 부르는 테스트의 기술 번호. skills.csv 의 knight_slash(1)·mage_bolt(4)와 같은 번호다.
    inline constexpr Common::SkillId kMeleeSkill = ClassSpec::kDefaultBasicAttack.id;
    inline constexpr Common::SkillId kRangedSkill{4};

    inline constexpr Common::SkillSpec kTestRangedAttack{.range = 20.0f, .cooldownMs = 1000, .damage = 12, .id = kRangedSkill, .maxTargets = 1};

    inline constexpr ClassSpec kTestMage{
        .classId = Common::ECharacterClass::Mage,
        .maxHp = 100,
        .moveSpeed = 30.0f,
        .skills = {kTestRangedAttack},
        .skillCount = 1,
    };

    // 판정(CombatResolver::Request)을 직접 부르는 테스트가 기술 번호로 수치를 고른다.
    [[nodiscard]] constexpr Common::SkillSpec TestSkillSpec(const Common::SkillId skill) noexcept
    {
        return skill == kMeleeSkill ? kTestClassSpec.BasicAttack() : kTestRangedAttack;
    }

    // GameData::LoadFromText 에 넣는 skills.csv(Shared/Data/skills.csv 와 같은 줄들).
    inline constexpr std::string_view kTestSkillsCsv =
        "id,key,name,shape,origin,range,size,angle,width,cast_ms,cooldown_ms,damage,projectile_speed,max_targets,effect,duration_ms\n"
        "1,knight_slash,베기,single,target,5,0,0,0,0,600,20,0,1,none,0\n"
        "2,knight_cleave,휩쓸기,fan,self,6,7,120,0,300,4000,24,0,5,none,0\n"
        "3,knight_thrust,관통 찌르기,line,self,10,10,0,3,500,6000,30,0,4,none,0\n"
        "4,mage_bolt,마력탄,single,target,20,0,0,0,0,1000,15,40,1,none,0\n"
        "5,mage_flame,화염 폭발,circle,target,14,6,0,0,1000,6000,22,0,8,none,0\n"
        "6,mage_lance,번개 창,line,self,18,18,0,2.5,600,5000,18,0,6,none,0\n"
        "7,reflect_kill,반사 처치,self,self,0,0,0,0,0,30000,0,0,1,reflect_kill,15000\n"
        "20,boss_slam,땅 찍기,circle,self,0,8,0,0,1000,6000,25,0,16,none,0\n";

    // 반사 처치(skills.csv 7, 두 직업 모두 4번 칸).
    inline constexpr Common::SkillId kReflectSkill{7};

    // GameData::LoadFromText 에 넣는 classes.csv. 직업이 다 있어야 읽힌다(ClassTable::Load), 기술은 위 표의 id.
    inline constexpr std::string_view kTestClassesCsv =
        "id,key,hp,move_speed,skills\n"
        "1,knight,150,30,1|2|3|7\n"
        "2,mage,90,27,4|5|6|7\n";

    // 위 skills.csv 의 한 줄(SkillTable 로 읽은 수치). 시전·범위·투사체 기술을 쓰는 테스트가 실제 표 수치로 선다.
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

    // 위 classes.csv 의 기술 네 개를 단 직업(HP·속도는 kTestClassSpec 그대로). 기사 1|2|3|7, 마법사 4|5|6|7(7 = 반사 처치).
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
    // 테스트의 레벨 표(Shared/Data/levels.csv 와 같은 수치, Docs/levels.html). 1 -> 2 에 100, 2 -> 3 에 200 ... 10 이 최대.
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

    // 레벨 모델(LevelTest 가 바로 세운다, 플레이어는 TestPlayer.h 가 같은 표로 넣는다). 기본은 레벨 1·경험치 0 + 위 표.
    [[nodiscard]] inline LevelModel TestLevel(const Common::LevelInfo start = Common::kStartLevel)
    {
        return LevelModel{start, kTestLevels};
    }
}
