#include <gtest/gtest.h>

#include "TestClasses.h"
#include "TestPlayer.h"

#include "Data/GameData.h"
#include "Loot/Loot.h"
#include "Monster/Monster.h"
#include "Player/BagModel.h"
#include "Player/CurrencyModel.h"
#include "Player/Player.h"
#include "Player/PlayerContext.h"
#include "Player/PlayerLoot.h"
#include "Task/ZoneUnitOfWork.h"
#include "Unit/CombatComponent.h"
#include "Zone/Zone.h"

#include "Server/Common/Src/ContentLimit.h"
#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Core/Src/Base/RUID.h"
#include "Server/Core/Src/Network/SessionHolder.h"
#include "Server/Core/Src/Task/UnitOfWork.h"

#include "TestUnitOfWork.h"

// World 연결은 비워 둔다: 결과 패킷·World 보고는 나가지 않고 메모리 상태만 본다(DB 반영은 WorldTests).
namespace
{
    using TestSupport::kTestClassSpec;

    using namespace std::chrono_literals;
    using Clock = std::chrono::steady_clock;
    using Common::UnitId;

    using TestSupport::RecordingUnitOfWork;

    // 존 없이 가방만 볼 때 AddItem 에 넘기는 묶음 상한(zone.cfg bag.max_stack 기본값).
    constexpr int32_t kMaxItemStack = ZoneLimits{}.maxItemStack;

    class LootTestBase : public ::testing::Test
    {
    protected:
        static void SetUpTestSuite()
        {
            if (!Core::Ruid::IsInitialized())
            {
                Core::Ruid::Init(150);
            }
        }

        // 가방에 넣는 길(PlayerBag::AddItem)이 items.csv 로 번호와 묶음 상한을 본다. 다른 테스트가 전역 표를 바꿔 끼워 테스트마다 다시 읽는다.
        void SetUp() override
        {
            GameData::LoadFromText(TestSupport::kTestZonesCsv, TestSupport::kTestMonstersCsv,
                                   TestSupport::kTestSpawnsCsv, TestSupport::kTestClassesCsv,
                                   TestSupport::kTestSkillsCsv);
        }

        void TearDown() override { GameData::Unload(); }
    };

    using BagModelTest = LootTestBase;

    TEST_F(BagModelTest, FirstItemMakesAStackWithAnIdThenOnlyTheCountGrows)
    {
        BagModel bag({});
        RecordingUnitOfWork first;
        ASSERT_EQ(bag.AddItem(Common::ItemTemplateId{2}, 1, kMaxItemStack, first), EErrorCode::Success);
        ASSERT_EQ(first.GetTasks().size(), 1u);
        ASSERT_EQ(first.GetTasks()[0]->Kind(), static_cast<uint16_t>(Common::ETaskType::ItemAdd));
        const auto& added = static_cast<const Common::ItemAddTask&>(*first.GetTasks()[0]).Value();
        const auto itemId = added.New().itemId;
        EXPECT_FALSE(added.Prev().IsValid()) << "새 묶음의 Prev 는 빈 값(kEmpty)";
        EXPECT_TRUE(itemId.IsValid()) << "처음 생긴 묶음은 RUID 를 받는다";

        RecordingUnitOfWork second;
        ASSERT_EQ(bag.AddItem(Common::ItemTemplateId{2}, 2, kMaxItemStack, second), EErrorCode::Success);
        ASSERT_EQ(second.GetTasks().size(), 1u);
        ASSERT_EQ(second.GetTasks()[0]->Kind(), static_cast<uint16_t>(Common::ETaskType::ItemCount));
        const auto& count = static_cast<const Common::ItemCountTask&>(*second.GetTasks()[0]).Value();
        EXPECT_EQ(count.New().itemId, itemId) << "같은 종류는 새 id 없이 같은 묶음에 쌓인다";
        EXPECT_EQ(count.Prev().itemId, itemId) << "New·Prev 는 같은 묶음";
        EXPECT_EQ(count.New().templateId, Common::ItemTemplateId{2});
        EXPECT_EQ(count.Prev().templateId, Common::ItemTemplateId{2});
        EXPECT_EQ(count.Prev().count, 1);
        EXPECT_EQ(count.New().count, 3);

        EXPECT_EQ(bag.GetStackCount(), 1u);
        EXPECT_EQ(bag.CountOf(Common::ItemTemplateId{2}), 3);
    }

    TEST_F(BagModelTest, FullStackSpillsIntoANewStackAndAFullBagChangesNothing)
    {
        BagModel bag({Common::ItemInfo{Common::ItemId{4097}, Common::ItemTemplateId{3}, kMaxItemStack - 1}});
        RecordingUnitOfWork spill;
        ASSERT_EQ(bag.AddItem(Common::ItemTemplateId{3}, 3, kMaxItemStack, spill), EErrorCode::Success);
        ASSERT_EQ(spill.GetTasks().size(), 2u) << "남은 1칸을 채우고(개수 변경) 나머지 2개로 새 묶음";
        EXPECT_EQ(spill.GetTasks()[0]->Kind(), static_cast<uint16_t>(Common::ETaskType::ItemCount));
        EXPECT_EQ(spill.GetTasks()[1]->Kind(), static_cast<uint16_t>(Common::ETaskType::ItemAdd));
        EXPECT_EQ(bag.GetStackCount(), 2u);
        EXPECT_EQ(bag.CountOf(Common::ItemTemplateId{3}), kMaxItemStack + 2);

        // 칸을 다 채운다. 다른 종류는 같은 묶음에 쌓이지 않으므로 칸마다 다 찬 묶음을 둔다.
        std::vector<Common::ItemInfo> fullBagItems;
        for (size_t index = 0; index < Common::kMaxBagSlots; ++index)
        {
            fullBagItems.push_back(Common::ItemInfo{Common::ItemId{static_cast<int64_t>(5000 + index)},
                                                    Common::ItemTemplateId{1}, kMaxItemStack});
        }
        BagModel fullBag(std::move(fullBagItems));
        RecordingUnitOfWork rejected;
        EXPECT_EQ(fullBag.AddItem(Common::ItemTemplateId{1}, 1, kMaxItemStack, rejected), EErrorCode::BagFull);
        EXPECT_EQ(fullBag.AddItem(Common::ItemTemplateId{2}, 1, kMaxItemStack, rejected), EErrorCode::BagFull);
        EXPECT_TRUE(rejected.IsEmpty()) << "실패하면 아무것도 바꾸지 않는다";
        EXPECT_EQ(fullBag.CountOf(Common::ItemTemplateId{1}),
                  static_cast<int64_t>(Common::kMaxBagSlots) * kMaxItemStack);

        RecordingUnitOfWork invalid;
        EXPECT_EQ(bag.AddItem(Common::kNoItem, 1, kMaxItemStack, invalid), EErrorCode::UnknownItemType);
        EXPECT_EQ(bag.AddItem(Common::ItemTemplateId{2}, 0, kMaxItemStack, invalid), EErrorCode::InvalidItemCount);
    }

    class PickupTest : public LootTestBase
    {
    protected:
        [[nodiscard]] Player::SPtr AddPlayer(const int64_t id, const float x, const float y,
                                                        std::vector<Common::ItemInfo> items = {})
        {
            auto player = TestSupport::MakePlayer(_worldLink, Core::SessionId{static_cast<uint64_t>(id)},
                                                  Common::PlayerId{id}, Common::ZoneId{1}, x, y,
                                                  TestSupport::kTestClassSpec, {.items = std::move(items)});
            (void)_zone.Units().TryAddUnit(player);
            return player;
        }

        [[nodiscard]] UnitId AddLoot(const float x, const float y, const Common::ItemTemplateId itemType,
                                     const int32_t amount)
        {
            const UnitId unitId{Core::Ruid::Create()};
            (void)_zone.Units().TryAddUnit(
                std::make_shared<Loot>(unitId, Common::ZoneId{1}, Common::Position{x, y}, itemType, amount));
            return unitId;
        }

        void Pickup(Player& player, const UnitId loot)
        {
            const auto payloadBytes = Common::ToBytes(Common::C2ZPickup{.loot = loot});
            _dispatcher.Dispatch(PacketId::C2ZPickup, PlayerContext{player, _zone, PacketId::C2ZPickup, payloadBytes},
                                 payloadBytes);
        }

        void Tick(const Clock::time_point now) { _zone.Tick(UnitTickContext{0, 0.1f, now, &_zone}); }

        [[nodiscard]] static int64_t Gold(const Player& player)
        {
            return player.Get<CurrencyModel>().Get(ECurrencyType::Gold);
        }

        static PlayerPacketDispatcher MakeDispatcher()
        {
            PlayerPacketDispatcher dispatcher;
            PlayerLoot::Register(dispatcher);
            return dispatcher;
        }

        PlayerPacketDispatcher _dispatcher = MakeDispatcher();
        Core::SessionHolder _worldLink;
        Zone _zone{ZoneDef{Common::ZoneId{1}, 0.0f, 100.0f, 0.0f, 100.0f}, _worldLink};
    };

    TEST_F(PickupTest, GoldGoesToTheWalletItemsStackInTheBagAndTheLootIsGone)
    {
        const auto player = AddPlayer(1, 10.0f, 10.0f);
        const auto gold = AddLoot(11.0f, 10.0f, Common::kNoItem, 6);
        const auto fur1 = AddLoot(10.0f, 11.0f, Common::ItemTemplateId{2}, 1);
        const auto fur2 = AddLoot(10.0f, 12.0f, Common::ItemTemplateId{2}, 1);

        Pickup(*player, gold);
        Pickup(*player, fur1);
        Pickup(*player, fur2);

        EXPECT_EQ(Gold(*player), 6);
        const auto& bag = player->Get<BagModel>();
        EXPECT_EQ(bag.GetStackCount(), 1u) << "두 번 주운 같은 종류는 묶음 하나";
        EXPECT_EQ(bag.CountOf(Common::ItemTemplateId{2}), 2);
        EXPECT_FALSE(_zone.Units().FindUnit(gold));
        EXPECT_FALSE(_zone.Units().FindUnit(fur1));
    }

    TEST_F(PickupTest, FailedUnitOfWorkRollsTheBagBack)
    {
        const auto empty = AddPlayer(1, 10.0f, 10.0f);
        {
            ZoneUnitOfWork unitOfWork(empty.get());
            ASSERT_EQ(empty->Get<BagModel>().AddItem(Common::ItemTemplateId{3}, 1, kMaxItemStack, unitOfWork),
                      EErrorCode::Success);
            ASSERT_EQ(empty->Get<BagModel>().GetStackCount(), 1u);
            unitOfWork.SetError(EErrorCode::RequestAborted);
        }
        EXPECT_EQ(empty->Get<BagModel>().GetStackCount(), 0u) << "새 묶음(ItemAdd)을 지운다";

        const auto two = AddPlayer(2, 10.0f, 10.0f,
                                   {Common::ItemInfo{Common::ItemId{4097}, Common::ItemTemplateId{3}, 2}});
        {
            ZoneUnitOfWork unitOfWork(two.get());
            ASSERT_EQ(two->Get<BagModel>().AddItem(Common::ItemTemplateId{3}, 3, kMaxItemStack, unitOfWork),
                      EErrorCode::Success);
            ASSERT_EQ(two->Get<BagModel>().CountOf(Common::ItemTemplateId{3}), 5);
            unitOfWork.SetError(EErrorCode::RequestAborted);
        }
        EXPECT_EQ(two->Get<BagModel>().CountOf(Common::ItemTemplateId{3}), 2) << "개수(ItemCount)를 이전 값으로";
        EXPECT_EQ(two->Get<BagModel>().GetStackCount(), 1u);

        const auto nearlyFull = AddPlayer(
            3, 10.0f, 10.0f, {Common::ItemInfo{Common::ItemId{4098}, Common::ItemTemplateId{3}, kMaxItemStack - 1}});
        {
            ZoneUnitOfWork unitOfWork(nearlyFull.get());
            ASSERT_EQ(nearlyFull->Get<BagModel>().AddItem(Common::ItemTemplateId{3}, 3, kMaxItemStack, unitOfWork),
                      EErrorCode::Success);
            ASSERT_EQ(nearlyFull->Get<BagModel>().GetStackCount(), 2u) << "남은 1칸 채우기(ItemCount) + 새 묶음(ItemAdd)";
            unitOfWork.SetError(EErrorCode::RequestAborted);
        }
        EXPECT_EQ(nearlyFull->Get<BagModel>().GetStackCount(), 1u) << "넘쳐 생긴 묶음을 지운다";
        EXPECT_EQ(nearlyFull->Get<BagModel>().CountOf(Common::ItemTemplateId{3}), kMaxItemStack - 1) << "채운 칸도 이전 개수로";
    }

    TEST_F(PickupTest, FarMissingAndAlreadyTakenLootIsRefused)
    {
        const auto nearPlayer = AddPlayer(1, 10.0f, 10.0f);
        const auto farPlayer = AddPlayer(2, 10.0f + Common::kPickupRange + 1.0f, 10.0f);
        const auto loot = AddLoot(10.0f, 10.0f, Common::kNoItem, 3);

        Pickup(*farPlayer, loot);
        EXPECT_EQ(Gold(*farPlayer), 0) << "거리 밖";
        EXPECT_TRUE(_zone.Units().FindUnit(loot)) << "거절되면 룻이 남는다";

        Pickup(*nearPlayer, loot);
        Pickup(*nearPlayer, loot);
        EXPECT_EQ(Gold(*nearPlayer), 3) << "두 번째는 이미 없다";

        Pickup(*nearPlayer, nearPlayer->GetUnitId());
        EXPECT_EQ(Gold(*nearPlayer), 3) << "룻이 아닌 유닛은 주울 수 없다";
    }

    TEST_F(PickupTest, DeadPlayerCannotPickUp)
    {
        const auto player = AddPlayer(1, 10.0f, 10.0f);
        const auto loot = AddLoot(10.0f, 10.0f, Common::kNoItem, 3);
        (void)player->Get<CombatComponent>().WLock()->TakeDamage(kTestClassSpec.maxHp, Clock::now());
        ASSERT_TRUE(player->IsDead());

        Pickup(*player, loot);
        EXPECT_EQ(Gold(*player), 0);
        EXPECT_TRUE(_zone.Units().FindUnit(loot)) << "거절되면 룻이 남는다";
    }

    TEST_F(PickupTest, FullBagLeavesTheItemOnTheGround)
    {
        std::vector<Common::ItemInfo> fullBagItems;
        for (size_t index = 0; index < Common::kMaxBagSlots; ++index)
        {
            fullBagItems.push_back(Common::ItemInfo{Common::ItemId{static_cast<int64_t>(6000 + index)},
                                                    Common::ItemTemplateId{1}, kMaxItemStack});
        }
        const auto player = AddPlayer(1, 10.0f, 10.0f, std::move(fullBagItems));
        const auto loot = AddLoot(10.0f, 10.0f, Common::ItemTemplateId{3}, 1);

        Pickup(*player, loot);
        EXPECT_TRUE(_zone.Units().FindUnit(loot));
        EXPECT_FALSE(_zone.Units().FindUnit(loot)->Get<LootComponent>()->IsTaken()) << "다른 사람이 주울 수 있게 남는다";
    }

    TEST_F(PickupTest, ManyPlayersRacingForOneLootGiveItToExactlyOne)
    {
        // 사람마다 자기 BASIC 레인에서 동시에 줍는다. 룻 칸의 잠금 안에서 먼저 표시한 한 명만 받아야 한다.
        constexpr int32_t kRounds = 200;
        constexpr int32_t kPlayers = 8;
        std::vector<Player::SPtr> players;
        for (int32_t index = 0; index < kPlayers; ++index)
        {
            players.push_back(AddPlayer(100 + index, 50.0f, 50.0f));
        }

        for (int32_t round = 0; round < kRounds; ++round)
        {
            const auto loot = AddLoot(50.0f, 50.0f, Common::kNoItem, 1);
            std::vector<std::jthread> threads;
            for (const auto& player : players)
            {
                threads.emplace_back([this, player, loot] { Pickup(*player, loot); });
            }
        }

        int64_t total = 0;
        for (const auto& player : players)
        {
            total += Gold(*player);
        }
        EXPECT_EQ(total, kRounds) << "룻 하나에 골드 1 -- 합이 룻 수와 같아야 한 번씩만 주워졌다";
    }

    TEST_F(PickupTest, KilledMonsterDropsLootThatDisappearsAfterItsLifetime)
    {
        const auto player = AddPlayer(1, 10.0f, 10.0f);
        const auto monster = std::make_shared<Monster>(UnitId{Core::Ruid::Create()}, Common::ZoneId{1},
                                                       Common::Position{12.0f, 10.0f}, kMonsterSpec);
        (void)_zone.Units().TryAddUnit(monster);
        const auto start = Clock::now();
        // 편입
        Tick(start);

        // 2단계(적용)를 거쳐 죽인다. 죽은 자리에 골드가 늘 떨어진다(아이템은 확률이라 세지 않는다).
        (void)monster->Get<CombatComponent>().WLock()->TakeDamage(kMonsterSpec.maxHp - 1, start);
        ASSERT_TRUE(_zone.Combat().Request(*player, monster->GetUnitId(), TestSupport::kMeleeSkill,
                                           kTestClassSpec.BasicAttack(), start));
        Tick(start);
        ASSERT_TRUE(monster->IsDead());
        const auto dropped = _zone.Loots().GetDroppedTotal();
        ASSERT_GE(dropped, 1u);
        EXPECT_EQ(_zone.Loots().GetActiveCount(), dropped);

        Tick(start + 29s);
        EXPECT_EQ(_zone.Loots().GetActiveCount(), dropped) << "30초 전에는 남아 있다";
        Tick(start + 30s);
        EXPECT_EQ(_zone.Loots().GetActiveCount(), 0u);
        EXPECT_EQ(_zone.Loots().GetExpiredTotal(), dropped);
    }

    // 만료 직전 룻을 줍기(BASIC)와 만료(TICK)가 동시에 잡는다. 진 줍기는 지갑·가방을 바꾸지 않아야 한다.
    TEST_F(PickupTest, PickupRacingTheExpiryGivesAtMostOnceAndTheLootIsGone)
    {
        constexpr int32_t kRounds = 200;
        const auto player = AddPlayer(1, 50.0f, 50.0f);
        const auto base = Clock::now();
        uint64_t looted = 0;

        for (int32_t round = 0; round < kRounds; ++round)
        {
            const auto start = base + std::chrono::minutes{round};
            _zone.Loots().Drop(MonsterSpec{.dropGold = 3, .dropItem = Common::ItemTemplateId{1}},
                               Common::Position{50.0f, 50.0f}, start);
            // 편입해 격자에 올린다
            Tick(start);

            std::vector<UnitId> loots;
            const auto visibleUnits = _zone.Aoi()->Visible(player->GetUnitId());
            for (const auto& unit : visibleUnits)
            {
                if (unit->Find<LootComponent>() != nullptr)
                {
                    loots.push_back(unit->GetUnitId());
                }
            }
            ASSERT_FALSE(loots.empty());
            looted += loots.size();

            const auto goldBefore = Gold(*player);
            // 위 Drop 의 dropItem
            const auto itemType = Common::ItemTemplateId{1};
            const auto itemsBefore = player->Get<BagModel>().CountOf(itemType);
            const auto expiredBefore = _zone.Loots().GetExpiredTotal();
            {
                const std::jthread picker([&] { for (const auto loot : loots) { Pickup(*player, loot); } });
                const std::jthread expirer([&] { _zone.Loots().Tick(start + 30s); });
            }

            const auto expired = _zone.Loots().GetExpiredTotal() - expiredBefore;
            const bool isGoldPicked = Gold(*player) != goldBefore;
            const bool isItemPicked = player->Get<BagModel>().CountOf(itemType) != itemsBefore;
            EXPECT_EQ(expired + (isGoldPicked ? 1u : 0u) + (isItemPicked ? 1u : 0u), loots.size())
                << "룻마다 줍기와 만료 중 정확히 한쪽만 처리한다";
            for (const auto loot : loots)
            {
                EXPECT_FALSE(_zone.Units().FindUnit(loot)) << "어느 쪽이 이기든 룻은 빠진다";
            }
            // 빠진 것을 정리한다
            Tick(start + 31s);
        }
        EXPECT_EQ(_zone.Loots().GetActiveCount(), 0u);
        EXPECT_GT(looted, 0u);
    }

    // 아이템 None 이면 확률과 상관없이 아이템이 없다.
    TEST_F(PickupTest, DropFollowsTheMonsterTableRow)
    {
        const auto start = Clock::now();
        _zone.Loots().Drop(MonsterSpec{.dropGold = 0, .dropItem = Common::kNoItem}, Common::Position{50.0f, 50.0f},
                           start);
        EXPECT_EQ(_zone.Loots().GetDroppedTotal(), 0u) << "떨어뜨릴 것이 없다";

        constexpr uint64_t kDrops = 50;
        for (uint64_t i = 0; i < kDrops; ++i)
        {
            _zone.Loots().Drop(MonsterSpec{.dropGold = 5, .dropItem = Common::kNoItem}, Common::Position{50.0f, 50.0f},
                               start);
        }
        EXPECT_EQ(_zone.Loots().GetDroppedTotal(), kDrops) << "골드만, 한 번에 하나씩";

        // 확률 0 이면 아이템을 적어도 없다.
        _zone.Loots().Drop(MonsterSpec{.dropGold = 0, .dropItem = Common::ItemTemplateId{2}, .dropChance = 0},
                           Common::Position{50.0f, 50.0f}, start);
        EXPECT_EQ(_zone.Loots().GetDroppedTotal(), kDrops);
    }

    // 학살 숲(monsters.csv drop_pick random, drop_chance 100): 잡을 때마다 아이템 하나, 종류는 풀 전체에 퍼진다.
    TEST_F(PickupTest, RandomDropAlwaysGivesAnItemFromThePool)
    {
        const auto start = Clock::now();
        constexpr MonsterSpec kRandom{
            .dropGold = 2, .dropItem = Common::kNoItem, .dropPick = EDropPick::Random, .dropChance = 100};
        std::vector<UnitId> items;
        constexpr int32_t kDrops = 60;
        for (int32_t i = 0; i < kDrops; ++i)
        {
            const auto droppedIds = _zone.Loots().Drop(kRandom, Common::Position{50.0f, 50.0f}, start);
            ASSERT_EQ(droppedIds.size(), 2u) << "골드 + 아이템";
            items.push_back(droppedIds.back());
        }
        // 편입
        Tick(start);
        std::set<Common::ItemTemplateId> types;
        for (const auto id : items)
        {
            const auto unit = _zone.Units().FindUnit(id);
            ASSERT_TRUE(unit);
            types.insert(unit->Get<LootComponent>()->GetTemplateId());
        }
        // monster.yml EDropPick 의 약속: items.csv 의 재료 전부. 손으로 적으면 재료를 더해도 풀과 같이 빠진 채 통과한다.
        const auto materials = GetGameData().GetAll<ItemRow>()
            | std::views::filter([](const ItemRow& row) { return row.itemType == EItemType::Material; })
            | std::views::transform(&ItemRow::id) | std::ranges::to<std::set>();
        EXPECT_EQ(materials,
                  (std::set<Common::ItemTemplateId>{Common::ItemTemplateId{1}, Common::ItemTemplateId{2},
                                                    Common::ItemTemplateId{3}})) << "지금 재료";
        EXPECT_EQ(types, materials)
            << "60번이면 세 종류가 다 나온다(하나라도 빠질 확률 3 x (2/3)^60, 약 10^-10)";
    }
}
