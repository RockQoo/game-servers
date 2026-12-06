#include <gtest/gtest.h>

#include "Data/GameData.h"

// 저장소의 실제 Shared/Data/*.csv 를 읽은 값(대표 행). 표를 읽는 코드가 바뀌어도(CodeGen 3단계 -- 손 표 클래스를 Shared/Schema/game-data.yml 생성물로
// 바꿈) 읽은 값은 그대로여야 한다. 이 파일은 바꾸기 전 코드에서 먼저 통과시킨 뒤 바꾼 코드에서 다시 통과시켰다.
// 클라이언트·봇(C#)도 같은 csv 를 읽어 같은 값을 내는지는 Tools/ClientTests 의 GameDataSnapshotTests 가 같은 값으로 본다.
// csv 수치를 일부러 고치면 이 테스트도 같이 고친다.
namespace
{
    using Common::ECharacterClass;
    using Common::ESkillEffect;
    using Common::ESkillOrigin;
    using Common::ESkillShape;
    using Common::SkillId;
    using Common::ZoneId;

    class GameDataSnapshotTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            const auto dataDir = std::filesystem::path(__FILE__).parent_path() / ".." / ".." / ".." / ".." / "Shared" / "Data";
            ASSERT_TRUE(std::filesystem::exists(dataDir / "zones.csv")) << dataDir.string();
            GameData::Load(dataDir.string());
        }

        void TearDown() override { GameData::Unload(); }
    };

    TEST_F(GameDataSnapshotTest, Zones)
    {
        ASSERT_EQ(GetGameData().GetAll<ZoneDef>().size(), 4u);
        const auto* const one = GetGameData().Get<ZoneDef>(ZoneId{1});
        ASSERT_NE(one, nullptr);
        EXPECT_FLOAT_EQ(one->xMin, 0.0f);
        EXPECT_FLOAT_EQ(one->xMax, 200.0f);
        EXPECT_FLOAT_EQ(one->yMin, 200.0f);
        EXPECT_FLOAT_EQ(one->yMax, 400.0f);
        const auto* const four = GetGameData().Get<ZoneDef>(ZoneId{4});
        ASSERT_NE(four, nullptr);
        EXPECT_FLOAT_EQ(four->xMin, 200.0f);
        EXPECT_FLOAT_EQ(four->yMax, 200.0f);
        EXPECT_EQ(GetGameData().Get<ZoneDef>(ZoneId{5}), nullptr);
    }

    TEST_F(GameDataSnapshotTest, Monsters)
    {
        ASSERT_EQ(GetGameData().GetAll<MonsterSpec>().size(), 10u);
        const auto* const troll = GetGameData().Get<MonsterSpec>(9);
        ASSERT_NE(troll, nullptr);
        EXPECT_EQ(troll->templateId, 9);
        EXPECT_EQ(troll->maxHp, 400);
        EXPECT_FLOAT_EQ(troll->speed, 12.0f);
        EXPECT_FLOAT_EQ(troll->aggroRadius, 16.0f);
        EXPECT_FLOAT_EQ(troll->leashRadius, 45.0f);
        EXPECT_FLOAT_EQ(troll->bite.range, 7.0f);
        EXPECT_EQ(troll->bite.cooldownMs, 2500);
        EXPECT_EQ(troll->bite.damage, 25);
        EXPECT_EQ(troll->dropGold, 40);
        EXPECT_EQ(troll->dropItem, EItemType::Claw);
        EXPECT_EQ(troll->ai, EMonsterAi::Boss);
        EXPECT_EQ(troll->exp, 200);
        // 광역 기술 = skills.csv 20(boss_slam) 한 줄 그대로.
        EXPECT_EQ(troll->areaSkill.id, SkillId{20});
        EXPECT_EQ(troll->areaSkill.shape, ESkillShape::Circle);
        EXPECT_EQ(troll->areaSkill.origin, ESkillOrigin::Self);
        EXPECT_FLOAT_EQ(troll->areaSkill.size, 8.0f);
        EXPECT_EQ(troll->areaSkill.castMs, 1000);
        EXPECT_EQ(troll->areaSkill.cooldownMs, 6000);
        EXPECT_EQ(troll->areaSkill.damage, 25);
        EXPECT_EQ(troll->areaSkill.maxTargets, 16);

        const auto* const dummy = GetGameData().Get<MonsterSpec>(10);
        ASSERT_NE(dummy, nullptr);
        EXPECT_FLOAT_EQ(dummy->bite.range, 0.5f);
        EXPECT_EQ(dummy->bite.cooldownMs, 60000);
        EXPECT_EQ(dummy->dropItem, EItemType::None);
        EXPECT_EQ(dummy->ai, EMonsterAi::Dummy);
        EXPECT_EQ(dummy->exp, 0);
        EXPECT_FALSE(dummy->areaSkill.id.IsValid()) << "area_skill 0 = 없음";

        const auto* const goblinMage = GetGameData().Get<MonsterSpec>(4);
        ASSERT_NE(goblinMage, nullptr);
        EXPECT_EQ(goblinMage->ai, EMonsterAi::Ranged);
        EXPECT_EQ(goblinMage->dropItem, EItemType::Feather);
        EXPECT_FLOAT_EQ(goblinMage->bite.range, 12.0f);
        EXPECT_EQ(goblinMage->exp, 14);
        EXPECT_EQ(GetGameData().Get<MonsterSpec>(11), nullptr);
    }

    TEST_F(GameDataSnapshotTest, Skills)
    {
        ASSERT_EQ(GetGameData().GetAll<Common::SkillSpec>().size(), 8u);
        const auto* const lance = GetGameData().Get<Common::SkillSpec>(SkillId{6});
        ASSERT_NE(lance, nullptr);
        EXPECT_EQ(lance->shape, ESkillShape::Line);
        EXPECT_EQ(lance->origin, ESkillOrigin::Self);
        EXPECT_FLOAT_EQ(lance->range, 18.0f);
        EXPECT_FLOAT_EQ(lance->size, 18.0f);
        EXPECT_FLOAT_EQ(lance->width, 2.5f);
        EXPECT_EQ(lance->castMs, 600);
        EXPECT_EQ(lance->cooldownMs, 5000);
        EXPECT_EQ(lance->damage, 18);
        EXPECT_EQ(lance->maxTargets, 6);
        EXPECT_EQ(lance->effect, ESkillEffect::None);

        const auto* const cleave = GetGameData().Get<Common::SkillSpec>(SkillId{2});
        ASSERT_NE(cleave, nullptr);
        EXPECT_EQ(cleave->shape, ESkillShape::Fan);
        EXPECT_FLOAT_EQ(cleave->angleDeg, 120.0f);
        EXPECT_EQ(cleave->castMs, 300);

        const auto* const bolt = GetGameData().Get<Common::SkillSpec>(SkillId{4});
        ASSERT_NE(bolt, nullptr);
        EXPECT_EQ(bolt->origin, ESkillOrigin::Target);
        EXPECT_FLOAT_EQ(bolt->projectileSpeed, 40.0f);

        const auto* const reflect = GetGameData().Get<Common::SkillSpec>(SkillId{7});
        ASSERT_NE(reflect, nullptr);
        EXPECT_EQ(reflect->shape, ESkillShape::Self);
        EXPECT_EQ(reflect->effect, ESkillEffect::ReflectKill);
        EXPECT_EQ(reflect->durationMs, 15000);
        EXPECT_EQ(reflect->cooldownMs, 30000);
        EXPECT_EQ(GetGameData().Get<Common::SkillSpec>(SkillId{8}), nullptr);
    }

    TEST_F(GameDataSnapshotTest, Classes)
    {
        ASSERT_EQ(GetGameData().GetAll<ClassSpec>().size(), 2u);
        const auto* const knight = GetGameData().Get<ClassSpec>(ECharacterClass::Knight);
        ASSERT_NE(knight, nullptr);
        EXPECT_EQ(knight->maxHp, 150);
        EXPECT_FLOAT_EQ(knight->moveSpeed, 30.0f);
        ASSERT_EQ(knight->skillCount, 4);
        EXPECT_EQ(knight->skills[0].id, SkillId{1});
        EXPECT_EQ(knight->skills[1].id, SkillId{2});
        EXPECT_EQ(knight->skills[2].id, SkillId{3});
        EXPECT_EQ(knight->skills[3].id, SkillId{7});
        EXPECT_EQ(knight->skills[0].damage, 20) << "기술 수치는 skills.csv 줄 그대로";

        const auto* const mage = GetGameData().Get<ClassSpec>(ECharacterClass::Mage);
        ASSERT_NE(mage, nullptr);
        EXPECT_EQ(mage->maxHp, 90);
        EXPECT_FLOAT_EQ(mage->moveSpeed, 27.0f);
        ASSERT_EQ(mage->skillCount, 4);
        EXPECT_EQ(mage->skills[1].id, SkillId{5});
        EXPECT_FLOAT_EQ(mage->skills[1].size, 6.0f);
        EXPECT_EQ(mage->skills[3].effect, ESkillEffect::ReflectKill);
    }

    TEST_F(GameDataSnapshotTest, Levels)
    {
        const auto levels = GetGameData().GetAll<LevelSpec>();
        ASSERT_EQ(levels.size(), 10u);
        EXPECT_EQ(levels[0].level, 1);
        EXPECT_EQ(levels[0].expToNext, 100);
        const auto* const five = GetGameData().Get<LevelSpec>(5);
        ASSERT_NE(five, nullptr);
        EXPECT_EQ(five->expToNext, 800);
        EXPECT_EQ(five->hpPct, 140);
        EXPECT_EQ(five->attackPct, 120);
        EXPECT_TRUE(levels[9].IsMax());
        EXPECT_EQ(levels[9].hpPct, 200);
        EXPECT_EQ(levels[9].attackPct, 150);
        EXPECT_EQ(GetGameData().Get<LevelSpec>(11), nullptr);
    }

    TEST_F(GameDataSnapshotTest, Spawns)
    {
        const auto* const one = GetGameData().Get<ZoneSpawnList>(ZoneId{1});
        ASSERT_NE(one, nullptr);
        // 격자: 고블린 6·코볼트 6·암살자 4 를 번갈아(1,2,3,1,2,3,...,1,2,1,2).
        ASSERT_EQ(one->monsters.size(), 16u);
        EXPECT_EQ(one->monsters[0]->templateId, 1);
        EXPECT_EQ(one->monsters[1]->templateId, 2);
        EXPECT_EQ(one->monsters[2]->templateId, 3);
        EXPECT_EQ(one->monsters[12]->templateId, 1);
        EXPECT_EQ(one->monsters[15]->templateId, 2);
        // 정해진 자리: 테스트 몹 1 + 몰이 코볼트 12(반지름 7) + 몰이 암살자 12(반지름 10).
        ASSERT_EQ(one->fixed.size(), 25u);
        EXPECT_EQ(one->fixed[0].spec->templateId, 10);
        EXPECT_FLOAT_EQ(one->fixed[0].offset.x, 197.0f);
        EXPECT_FLOAT_EQ(one->fixed[0].offset.y, 100.0f);
        EXPECT_FALSE(one->fixed[0].respawn.has_value());
        EXPECT_EQ(one->fixed[1].spec->templateId, 2);
        EXPECT_FLOAT_EQ(one->fixed[1].offset.x, 47.0f) << "원 위 첫 자리 = 중심 + (반지름, 0)";
        EXPECT_FLOAT_EQ(one->fixed[1].offset.y, 160.0f);
        ASSERT_TRUE(one->fixed[1].respawn.has_value());
        EXPECT_EQ(one->fixed[1].respawn->count(), 1000);
        EXPECT_EQ(one->fixed[13].spec->templateId, 3);
        EXPECT_FLOAT_EQ(one->fixed[13].offset.x, 50.0f);

        const auto* const four = GetGameData().Get<ZoneSpawnList>(ZoneId{4});
        ASSERT_NE(four, nullptr);
        EXPECT_EQ(four->monsters.size(), 16u);
        EXPECT_TRUE(four->fixed.empty());
        EXPECT_EQ(std::ranges::count(four->monsters, 9, [](const MonsterSpec* spec) { return spec->templateId; }), 1) << "트롤 1";
    }
}
