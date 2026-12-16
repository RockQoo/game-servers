#include <gtest/gtest.h>

#include "Data/GameData.h"

// 실제 Shared/Data/*.csv 의 대표 행: 표를 읽는 코드가 바뀌어도 읽은 값은 그대로여야 한다(C# 쪽은 ClientTests GameDataSnapshotTests 가 같은 값).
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
            const auto dataDir = std::filesystem::path(__FILE__).parent_path() / ".." / ".." / ".." / ".." / "Shared"
                / "Data";
            ASSERT_TRUE(std::filesystem::exists(dataDir / "zones.csv")) << dataDir.string();
            GameData::Load(dataDir.string());
        }

        void TearDown() override { GameData::Unload(); }
    };

    TEST_F(GameDataSnapshotTest, Zones)
    {
        // 3x2, 한 변 400. 위 줄 = 고블린(2) | 마을(1) | 오크(3), 아래 줄 = 언데드(4) | 학살 숲(5) | 골렘(6).
        ASSERT_EQ(GetGameData().GetAll<ZoneDef>().size(), 6u);
        const auto* const village = GetGameData().Get<ZoneDef>(ZoneId{1});
        ASSERT_NE(village, nullptr);
        EXPECT_FLOAT_EQ(village->xMin, 400.0f);
        EXPECT_FLOAT_EQ(village->xMax, 800.0f);
        EXPECT_FLOAT_EQ(village->yMin, 400.0f);
        EXPECT_FLOAT_EQ(village->yMax, 800.0f);
        EXPECT_EQ(GetGameData().Get<ZoneRow>(ZoneId{1})->maxMonsters, 1000);
        const auto* const golem = GetGameData().Get<ZoneDef>(ZoneId{6});
        ASSERT_NE(golem, nullptr);
        EXPECT_FLOAT_EQ(golem->xMin, 800.0f);
        EXPECT_FLOAT_EQ(golem->yMax, 400.0f);
        EXPECT_EQ(GetGameData().Get<ZoneDef>(ZoneId{7}), nullptr);
    }

    TEST_F(GameDataSnapshotTest, Monsters)
    {
        ASSERT_EQ(GetGameData().GetAll<MonsterSpec>().size(), 20u);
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
        EXPECT_EQ(troll->dropItem, Common::ItemTemplateId{3});
        EXPECT_EQ(troll->ai, EMonsterAi::Boss);
        EXPECT_EQ(troll->exp, 200);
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
        EXPECT_EQ(dummy->dropItem, Common::kNoItem);
        EXPECT_EQ(dummy->ai, EMonsterAi::Dummy);
        EXPECT_EQ(dummy->exp, 0);
        EXPECT_FALSE(dummy->areaSkill.id.IsValid()) << "area_skill 0 = 없음";

        const auto* const goblinMage = GetGameData().Get<MonsterSpec>(4);
        ASSERT_NE(goblinMage, nullptr);
        EXPECT_EQ(goblinMage->ai, EMonsterAi::Ranged);
        EXPECT_EQ(goblinMage->dropItem, Common::ItemTemplateId{1});
        EXPECT_FLOAT_EQ(goblinMage->bite.range, 12.0f);
        EXPECT_EQ(goblinMage->exp, 14);
        EXPECT_EQ(goblinMage->dropPick, EDropPick::Item);
        EXPECT_EQ(goblinMage->dropChance, 30);

        const auto* const colossus = GetGameData().Get<MonsterSpec>(18);
        ASSERT_NE(colossus, nullptr);
        EXPECT_EQ(colossus->ai, EMonsterAi::Boss);
        EXPECT_EQ(colossus->maxHp, 1500);
        EXPECT_EQ(colossus->areaSkill.id, SkillId{20});
        EXPECT_EQ(colossus->dropChance, 100);

        // 학살 숲: 약하고, 아이템을 늘 무작위로.
        const auto* const rat = GetGameData().Get<MonsterSpec>(19);
        ASSERT_NE(rat, nullptr);
        EXPECT_EQ(rat->maxHp, 20);
        EXPECT_EQ(rat->dropGold, 2);
        EXPECT_EQ(rat->dropItem, Common::kNoItem);
        EXPECT_EQ(rat->dropPick, EDropPick::Random);
        EXPECT_EQ(rat->dropChance, 100);

        // 훈련장 허수아비: 죽지 않는 과녁.
        const auto* const scarecrow = GetGameData().Get<MonsterSpec>(20);
        ASSERT_NE(scarecrow, nullptr);
        EXPECT_EQ(scarecrow->ai, EMonsterAi::Dummy);
        EXPECT_EQ(scarecrow->maxHp, 300);
        EXPECT_EQ(scarecrow->bite.damage, 0);
        EXPECT_EQ(scarecrow->exp, 0);
        EXPECT_EQ(GetGameData().Get<MonsterSpec>(21), nullptr);
    }

    TEST_F(GameDataSnapshotTest, Skills)
    {
        ASSERT_EQ(GetGameData().GetAll<Common::SkillSpec>().size(), 27u);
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
        EXPECT_EQ(lance->HitCount(), 1u);
        EXPECT_EQ(lance->HitTimeMs(0), 120) << "hit_times_ms(옛 hit_ms 값 그대로)";
        EXPECT_EQ(lance->count, 1) << "새 열의 기본값";
        EXPECT_EQ(lance->casterMove, Common::ESkillMove::None);

        // 기사 기본 공격 3단(샌드박스 m x 4 + 대상 반지름 0.5m)
        const auto* const slash = GetGameData().Get<Common::SkillSpec>(SkillId{1});
        ASSERT_NE(slash, nullptr);
        EXPECT_EQ(slash->shape, ESkillShape::Fan);
        EXPECT_FLOAT_EQ(slash->size, 11.6f);
        EXPECT_FLOAT_EQ(slash->angleDeg, 120.0f);
        EXPECT_EQ(slash->HitTimeMs(0), 250);
        const auto* const spin = GetGameData().Get<Common::SkillSpec>(SkillId{9});
        ASSERT_NE(spin, nullptr);
        EXPECT_EQ(spin->shape, ESkillShape::Circle);
        EXPECT_EQ(spin->origin, ESkillOrigin::Self);
        EXPECT_FLOAT_EQ(spin->knockback, 6.0f);

        const auto* const heavy = GetGameData().Get<Common::SkillSpec>(SkillId{11});
        ASSERT_NE(heavy, nullptr);
        ASSERT_EQ(heavy->HitCount(), 4u);
        EXPECT_EQ(heavy->HitTimeMs(3), 2600);

        const auto* const dash = GetGameData().Get<Common::SkillSpec>(SkillId{14});
        ASSERT_NE(dash, nullptr);
        EXPECT_EQ(dash->casterMove, Common::ESkillMove::Charge);
        EXPECT_FLOAT_EQ(dash->moveDistance, 16.0f);
        EXPECT_EQ(dash->moveFromMs, 50);
        EXPECT_EQ(dash->moveToMs, 600);

        const auto* const axes = GetGameData().Get<Common::SkillSpec>(SkillId{17});
        ASSERT_NE(axes, nullptr);
        EXPECT_TRUE(axes->IsStraightProjectile());
        EXPECT_EQ(axes->count, 3);
        EXPECT_FLOAT_EQ(axes->spreadDeg, 30.0f);
        EXPECT_FLOAT_EQ(axes->projectileSpeed, 64.0f);

        const auto* const bolt = GetGameData().Get<Common::SkillSpec>(SkillId{4});
        ASSERT_NE(bolt, nullptr);
        EXPECT_TRUE(bolt->IsStraightProjectile());
        EXPECT_FLOAT_EQ(bolt->projectileSpeed, 88.0f);

        const auto* const meteor = GetGameData().Get<Common::SkillSpec>(SkillId{24});
        ASSERT_NE(meteor, nullptr);
        EXPECT_EQ(meteor->castMs, 1500);
        EXPECT_FLOAT_EQ(meteor->Reach(), 20.0f);

        const auto* const blink = GetGameData().Get<Common::SkillSpec>(SkillId{25});
        ASSERT_NE(blink, nullptr);
        EXPECT_EQ(blink->shape, ESkillShape::Self);
        EXPECT_EQ(blink->casterMove, Common::ESkillMove::Blink);
        EXPECT_FLOAT_EQ(blink->moveDistance, 32.0f);

        const auto* const chain = GetGameData().Get<Common::SkillSpec>(SkillId{27});
        ASSERT_NE(chain, nullptr);
        EXPECT_EQ(chain->shape, ESkillShape::Chain);
        EXPECT_EQ(chain->count, 4);
        EXPECT_FLOAT_EQ(chain->chainRange, 22.0f);

        const auto* const arrow = GetGameData().Get<Common::SkillSpec>(SkillId{30});
        ASSERT_NE(arrow, nullptr);
        EXPECT_EQ(arrow->shape, ESkillShape::Line);
        EXPECT_EQ(arrow->maxTargets, 1);
        EXPECT_FALSE(arrow->HasDelayedHits()) << "레이는 즉시 맞는다";

        const auto* const reflect = GetGameData().Get<Common::SkillSpec>(SkillId{7});
        ASSERT_NE(reflect, nullptr);
        EXPECT_EQ(reflect->shape, ESkillShape::Self);
        EXPECT_EQ(reflect->effect, ESkillEffect::ReflectKill);
        EXPECT_EQ(reflect->durationMs, 15000);
        EXPECT_EQ(reflect->cooldownMs, 30000);
        EXPECT_EQ(GetGameData().Get<Common::SkillSpec>(SkillId{19}), nullptr);
    }

    TEST_F(GameDataSnapshotTest, Classes)
    {
        ASSERT_EQ(GetGameData().GetAll<ClassSpec>().size(), 3u);
        const auto* const knight = GetGameData().Get<ClassSpec>(ECharacterClass::Knight);
        ASSERT_NE(knight, nullptr);
        EXPECT_EQ(knight->maxHp, 150);
        EXPECT_FLOAT_EQ(knight->moveSpeed, 30.0f);
        ASSERT_EQ(knight->basicSkillCount, 3);
        ASSERT_EQ(knight->skillCount, 13);
        EXPECT_EQ(knight->skills[0].id, SkillId{1});
        EXPECT_EQ(knight->skills[1].id, SkillId{8});
        EXPECT_EQ(knight->skills[2].id, SkillId{9});
        EXPECT_EQ(knight->QuickSkills().front().id, SkillId{10});
        EXPECT_EQ(knight->QuickSkills().back().id, SkillId{7});
        EXPECT_EQ(knight->skills[0].damage, 18) << "기술 수치는 skills.csv 줄 그대로";
        EXPECT_EQ(knight->FindSkill(SkillId{2}), nullptr) << "옛 휩쓸기는 직업이 고르지 않는다";

        const auto* const mage = GetGameData().Get<ClassSpec>(ECharacterClass::Mage);
        ASSERT_NE(mage, nullptr);
        EXPECT_EQ(mage->maxHp, 90);
        EXPECT_FLOAT_EQ(mage->moveSpeed, 27.0f);
        ASSERT_EQ(mage->basicSkillCount, 1);
        ASSERT_EQ(mage->skillCount, 9);
        EXPECT_EQ(mage->skills[1].id, SkillId{21});
        EXPECT_FLOAT_EQ(mage->skills[1].size, 4.0f);
        EXPECT_EQ(mage->skills[8].effect, ESkillEffect::ReflectKill);

    }

    TEST_F(GameDataSnapshotTest, ArcherHasOnlyABasicAttack)
    {
        const auto* const archer = GetGameData().Get<ClassSpec>(ECharacterClass::Archer);
        ASSERT_NE(archer, nullptr);
        EXPECT_EQ(archer->maxHp, 110);
        EXPECT_EQ(archer->maxMp, 0);
        ASSERT_EQ(archer->skillCount, 1) << "기술 없이 기본 공격 하나";
        EXPECT_EQ(archer->BasicAttack().id, SkillId{30});
        EXPECT_TRUE(archer->QuickSkills().empty());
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

    // spawns.csv 는 생성기(Tools/ZoneLayout/build-layout.mjs)가 만든다. 자리 하나하나 대신 규칙을 본다. 자세히: Docs/zone-layout.html
    TEST_F(GameDataSnapshotTest, Spawns)
    {
        // 마을: 훈련장 허수아비(20, 죽지 않음) 4개뿐이고 그 사각형이 training_areas.csv 한 줄이다.
        const auto* const village = GetGameData().Get<ZoneSpawnList>(ZoneId{1});
        ASSERT_NE(village, nullptr);
        ASSERT_EQ(village->fixedSpawns.size(), 4u);
        const auto trainingAreas = GetGameData().GetAll<TrainingAreaRow>();
        ASSERT_EQ(trainingAreas.size(), 1u);
        EXPECT_EQ(trainingAreas.front().zone, ZoneId{1});
        for (const auto& spot : village->fixedSpawns)
        {
            EXPECT_EQ(spot.spec->ai, EMonsterAi::Dummy);
            EXPECT_LT(std::abs(spot.offset.x - trainingAreas.front().x), trainingAreas.front().halfWidth);
            EXPECT_LT(std::abs(spot.offset.y - trainingAreas.front().y), trainingAreas.front().halfHeight);
        }

        // 사냥터: 작은 무리를 고르게(존마다 대략 60~100), 시체·부활은 기본(학살 숲 포함).
        for (const auto zoneId : {ZoneId{2}, ZoneId{3}, ZoneId{4}, ZoneId{5}, ZoneId{6}})
        {
            const auto* const list = GetGameData().Get<ZoneSpawnList>(zoneId);
            ASSERT_NE(list, nullptr);
            EXPECT_TRUE(list->monsters.empty()) << "격자 배치 없이 무리만";
            EXPECT_GE(list->fixedSpawns.size(), 60u) << "존 " << zoneId.Value();
            EXPECT_LE(list->fixedSpawns.size(), 110u) << "존 " << zoneId.Value();
            for (const auto& fixed : list->fixedSpawns)
            {
                EXPECT_FALSE(fixed.corpse.has_value()) << "시체 기본 3초";
                EXPECT_FALSE(fixed.respawn.has_value()) << "부활 기본 5초";
            }
        }

        const auto* const golem = GetGameData().Get<ZoneSpawnList>(ZoneId{6});
        const auto bosses = std::ranges::count(golem->fixedSpawns, 18, [](const ZoneSpawnList::Fixed& fixed)
        {
            return fixed.spec->templateId;
        });
        EXPECT_EQ(bosses, 1) << "골렘 바위 보스는 하나";
        const auto boss = std::ranges::find(golem->fixedSpawns, 18, [](const ZoneSpawnList::Fixed& fixed)
        {
            return fixed.spec->templateId;
        });
        EXPECT_FLOAT_EQ(boss->offset.x, 200.0f) << "존 한가운데";
        EXPECT_FLOAT_EQ(boss->offset.y, 200.0f);

        // 학살 숲: 약한 한 종류.
        for (const auto& fixed : GetGameData().Get<ZoneSpawnList>(ZoneId{5})->fixedSpawns)
        {
            EXPECT_EQ(fixed.spec->templateId, 19);
        }

        // 테스트 몹은 존 2·4 경계 양쪽에 하나씩.
        for (const auto zoneId : {ZoneId{2}, ZoneId{4}})
        {
            const auto& fixedSpawns = GetGameData().Get<ZoneSpawnList>(zoneId)->fixedSpawns;
            EXPECT_EQ(std::ranges::count(fixedSpawns, 10,
                                         [](const ZoneSpawnList::Fixed& spot) { return spot.spec->templateId; }),
                      1);
        }
    }
}
