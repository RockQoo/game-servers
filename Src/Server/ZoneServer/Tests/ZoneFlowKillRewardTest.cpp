#include "ZoneFlowHarness.h"

// 처치 즉시 지급(룻)과 처치 경험치·레벨. 받침은 ZoneFlowHarness.h.
namespace
{
    using namespace ZoneFlow;

    // ── 2. 처치 즉시 지급(Docs/farming.html)──────────────────────────────────────
    // 파이프라인 없이 TickProcessor 가 하는 일(TakeKillLoots → EZoneMsg::KillLoot)을 받침이 대신해 BASIC 처리기에 넣는다.

    class ZoneFlowKillLootTest : public ZoneFlowTest
    {
    protected:
        // 지금 이 존의 그 사람(없으면 빈 객체)이 죽인 것으로 넣는다.
        void KillLoot(const int64_t playerId, std::vector<UnitId> loots)
        {
            ASSERT_NO_FATAL_FAILURE(GrantKillLoot(::KillLoot{
                .killer = Common::PlayerId{playerId}, .killerObject = Find(playerId), .loots = std::move(loots)}));
        }

        // TickProcessor 와 같은 변환·같은 owner 로 넣는다(레인 고르기 PushMsg 는 파이프라인이 있어야 해 보지 않는다).
        void GrantKillLoot(::KillLoot&& killLoot)
        {
            auto body = TickProcessor::ToKillLootBody(std::move(killLoot));
            Core::Message message{};
            message.msgType = static_cast<uint32_t>(EZoneMsg::KillLoot);
            message.msgOwnerId = Core::OwnerId{body.playerId.Value()};
            message.body = std::make_shared<KillLootBody>(std::move(body));
            ASSERT_NO_FATAL_FAILURE(_processor.OnMessage(message));
            ASSERT_NO_FATAL_FAILURE(Drain());
        }

        [[nodiscard]] UnitId AddLoot(const float x, const float y, const Common::ItemTemplateId itemType,
                                     const int32_t amount)
        {
            const UnitId loot{Core::Ruid::Create()};
            (void)_zone->Units().TryAddUnit(
                std::make_shared<Loot>(loot, _zone->GetZoneId(), Common::Position{x, y}, itemType, amount));
            return loot;
        }
    };

    TEST_F(ZoneFlowKillLootTest, KillersLootGoesStraightToTheWalletInOneUnitOfWork)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f));
        static constexpr MonsterSpec kGoldOnly{.dropGold = 6, .dropItem = Common::kNoItem};
        const UnitId monsterId{Core::Ruid::Create()};
        const auto monster = std::make_shared<Monster>(monsterId, _zone->GetZoneId(), Common::Position{152.0f, 50.0f},
                                                       kGoldOnly);
        (void)_zone->Units().TryAddUnit(monster);
        ASSERT_NO_FATAL_FAILURE(Tick());

        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        const auto now = std::chrono::steady_clock::now();
        (void)monster->Get<CombatComponent>().WLock()->TakeDamage(kGoldOnly.maxHp - 1, now);
        const auto& slash = player->GetClassSpec().BasicAttack();
        ASSERT_TRUE(_zone->Combat().Request(*player, monsterId, slash.id, slash, now));
        ASSERT_NO_FATAL_FAILURE(Tick());
        ASSERT_TRUE(monster->IsDead());

        auto killLoots = _zone->TakeKillLoots();
        ASSERT_EQ(killLoots.size(), 1u);
        ASSERT_EQ(killLoots[0].killer, Common::PlayerId{1});
        const auto loots = killLoots[0].loots;
        ASSERT_EQ(loots.size(), 1u) << "골드만 떨어뜨리는 몬스터";
        ASSERT_TRUE(_zone->Units().FindUnit(loots[0])) << "넣기 전엔 바닥에 있다";
        _timelineEvents.clear();

        ASSERT_NO_FATAL_FAILURE(GrantKillLoot(std::move(killLoots[0])));

        EXPECT_EQ(player->Get<CurrencyModel>().Get(ECurrencyType::Gold), 6);
        EXPECT_FALSE(_zone->Units().FindUnit(loots[0])) << "넣은 룻은 바닥에서 빠진다";
        const auto streams = EventsFor(1, PacketId::Z2WUnitOfWorkStream);
        ASSERT_EQ(streams.size(), 1u) << "골드 룻 하나 = UoW 하나";
        EXPECT_EQ(streams[0].As<Common::Z2WUnitOfWorkStream>().tasks.size(), 1u);
        const auto results = EventsFor(1, PacketId::Z2CTaskResult);
        ASSERT_EQ(results.size(), 1u);
        const auto result = results[0].As<Common::Z2CTaskResult>();
        EXPECT_EQ(result.errorCode, 0);
        EXPECT_EQ(result.requestPacketId, 0) << "요청 없이 서버가 넣어 준 것";
        ASSERT_EQ(result.tasks.size(), 1u);
        EXPECT_EQ(result.tasks[0].kind, static_cast<uint16_t>(Common::ETaskType::CurrencyUpdate));
    }

    TEST_F(ZoneFlowKillLootTest, FullBagLeavesTheItemOnTheGroundButTheGoldGoesIn)
    {
        Common::W2ZEnterZone enter{
            .head = Common::W2ZEnterZoneHead{.zoneId = _zone->GetZoneId(), .x = 150.0f, .y = 50.0f},
            .characterClass = Common::ECharacterClass::Knight};
        for (size_t index = 0; index < Common::kMaxBagSlots; ++index)
        {
            enter.items.push_back(Common::ItemInfo{Common::ItemId{static_cast<int64_t>(7000 + index)},
                                                   Common::ItemTemplateId{1}, ZoneLimits{}.maxItemStack});
        }
        ASSERT_NO_FATAL_FAILURE(FromWorld(1, enter));
        // 일부러 멀리 둔다: 즉시 지급은 거리를 보지 않는다.
        const auto gold = AddLoot(190.0f, 90.0f, Common::kNoItem, 5);
        const auto claw = AddLoot(190.8f, 90.0f, Common::ItemTemplateId{3}, 1);
        _timelineEvents.clear();

        ASSERT_NO_FATAL_FAILURE(KillLoot(1, {gold, claw}));

        EXPECT_EQ(Find(1)->Get<CurrencyModel>().Get(ECurrencyType::Gold), 5);
        EXPECT_FALSE(_zone->Units().FindUnit(gold));
        const auto left = _zone->Units().FindUnit(claw);
        ASSERT_TRUE(left) << "가방이 차서 못 넣은 아이템은 바닥에 남는다";
        EXPECT_FALSE(left->Get<LootComponent>()->IsTaken());
        const auto streams = EventsFor(1, PacketId::Z2WUnitOfWorkStream);
        ASSERT_EQ(streams.size(), 1u);
        EXPECT_EQ(streams[0].As<Common::Z2WUnitOfWorkStream>().tasks.size(), 1u) << "골드 하나만";
    }

    TEST_F(ZoneFlowKillLootTest, DeadOrGoneKillerGetsNothingAndTheLootStays)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f));
        ASSERT_NO_FATAL_FAILURE(Enter(2, 160.0f, 50.0f));
        (void)Find(1)->Get<CombatComponent>().WLock()->TakeDamage(100'000, std::chrono::steady_clock::now());
        ASSERT_TRUE(Find(1)->IsDead());
        const auto first = AddLoot(151.0f, 50.0f, Common::kNoItem, 3);
        const auto second = AddLoot(161.0f, 50.0f, Common::kNoItem, 3);
        ASSERT_NO_FATAL_FAILURE(Leave(2, Common::ELeaveReason::Disconnect));
        _timelineEvents.clear();

        ASSERT_NO_FATAL_FAILURE(KillLoot(1, {first}));
        ASSERT_NO_FATAL_FAILURE(KillLoot(2, {second}));

        EXPECT_TRUE(_timelineEvents.empty()) << "UoW 도 결과도 없다";
        EXPECT_EQ(Find(1)->Get<CurrencyModel>().Get(ECurrencyType::Gold), 0);
        EXPECT_TRUE(_zone->Units().FindUnit(first));
        EXPECT_TRUE(_zone->Units().FindUnit(second));
    }

    // 룻 하나 = 작업 단위 하나라 뒤 룻의 예외가 앞 룻의 골드를 되돌리지 않아야 한다.
    // 예외는 두 번째 룻을 줍기 직전 훅에서 던진다(아무것도 바꾸기 전).
    TEST_F(ZoneFlowKillLootTest, ExceptionOnALaterLootKeepsTheEarlierLootsGold)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f));
        const auto first = AddLoot(151.0f, 50.0f, Common::kNoItem, 5);
        const auto second = AddLoot(151.8f, 50.0f, Common::kNoItem, 7);
        _zone->SetKillLootGrantObserverForTest([second](const UnitId loot)
        {
            if (loot == second)
            {
                throw std::bad_alloc{};
            }
        });
        _timelineEvents.clear();

        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        EXPECT_THROW(PlayerLoot::GrantKillLoot(*player, *_zone, std::vector<UnitId>{first, second}), std::bad_alloc);
        _zone->SetKillLootGrantObserverForTest({});
        ASSERT_NO_FATAL_FAILURE(Drain());

        const bool isFirstOnFloor = static_cast<bool>(_zone->Units().FindUnit(first));
        const auto gold = player->Get<CurrencyModel>().Get(ECurrencyType::Gold);
        EXPECT_EQ(gold + (isFirstOnFloor ? 5 : 0) + (_zone->Units().FindUnit(second) ? 7 : 0), 12)
            << "골드는 지갑이나 바닥 어딘가에 다 있다";
        EXPECT_FALSE(isFirstOnFloor) << "앞 룻은 넣었다";
        EXPECT_EQ(gold, 5) << "앞 룻의 골드는 되돌리지 않는다";
        const auto left = _zone->Units().FindUnit(second);
        ASSERT_TRUE(left) << "예외가 난 룻은 바닥에 남는다";
        EXPECT_FALSE(left->Get<LootComponent>()->IsTaken());
        const auto streams = EventsFor(1, PacketId::Z2WUnitOfWorkStream);
        ASSERT_EQ(streams.size(), 1u) << "넣은 룻 하나의 UoW 만 World 로";
        EXPECT_EQ(streams[0].As<Common::Z2WUnitOfWorkStream>().tasks.size(), 1u);
        const auto results = EventsFor(1, PacketId::Z2CTaskResult);
        ASSERT_EQ(results.size(), 1u) << "넣은 룻의 성공 결과 하나만(예외 난 룻의 오류 결과는 없다)";
        EXPECT_EQ(results[0].As<Common::Z2CTaskResult>().errorCode, 0);
    }

    TEST_F(ZoneFlowKillLootTest, LootPickedUpByAnotherPlayerFirstIsNotGrantedAgain)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f));
        ASSERT_NO_FATAL_FAILURE(Enter(2, 160.0f, 50.0f));
        const auto gold = AddLoot(160.5f, 50.0f, Common::kNoItem, 5);
        const auto claw = AddLoot(170.0f, 50.0f, Common::ItemTemplateId{3}, 1);
        ASSERT_NO_FATAL_FAILURE(FromWorld(2, PacketId::C2ZPickup, Common::ToBytes(Common::C2ZPickup{.loot = gold})));
        ASSERT_EQ(Find(2)->Get<CurrencyModel>().Get(ECurrencyType::Gold), 5) << "2 가 먼저 주웠다";
        _timelineEvents.clear();

        ASSERT_NO_FATAL_FAILURE(KillLoot(1, {gold, claw}));

        EXPECT_EQ(Find(1)->Get<CurrencyModel>().Get(ECurrencyType::Gold), 0) << "먼저 주운 골드는 다시 주지 않는다";
        EXPECT_EQ(Find(2)->Get<CurrencyModel>().Get(ECurrencyType::Gold), 5);
        EXPECT_EQ(Find(1)->Get<BagModel>().CountOf(Common::ItemTemplateId{3}), 1) << "남은 아이템은 받는다";
        EXPECT_FALSE(_zone->Units().FindUnit(claw));
        const auto streams = EventsFor(1, PacketId::Z2WUnitOfWorkStream);
        ASSERT_EQ(streams.size(), 1u);
        EXPECT_EQ(streams[0].As<Common::Z2WUnitOfWorkStream>().tasks.size(), 1u) << "아이템 하나만";
    }

    // ── 5. 처치 경험치와 레벨(Docs/levels.html) ──────────────────────────────────

    class ZoneFlowLevelTest : public ZoneFlowKillLootTest
    {
    protected:
        static constexpr std::string_view kLevelsCsv =
            "level,exp_to_next,hp_pct,attack_pct\n"
            "1,100,100,100\n2,200,110,105\n3,350,120,110\n4,550,130,115\n5,800,140,120\n"
            "6,1100,150,125\n7,1500,160,130\n8,2000,170,135\n9,2600,180,140\n10,0,200,150\n";

        ZoneFlowLevelTest()
        {
            // 입장 처리가 전역 GameData 의 레벨 표로 LevelModel 을 세우므로 입장 전에 levels.csv 와 같은 수치로 다시 읽는다.
            GameData::LoadFromText(
                "id,column,row,size\n1,0,0,200\n",
                "id,hp,speed,aggro,leash,range,cooldown_ms,damage,gold,drop_item\n1,40,20,8,25,4,1200,4,3,\n",
                "zone,monster,count\n", TestSupport::kTestClassesCsv, TestSupport::kTestSkillsCsv, kLevelsCsv);
        }

        void EnterAt(const int64_t playerId, const float x, const float y, const Common::LevelInfo level)
        {
            ASSERT_NO_FATAL_FAILURE(FromWorld(playerId, Common::W2ZEnterZone{
                .head = Common::W2ZEnterZoneHead{.zoneId = _zone->GetZoneId(), .x = x, .y = y},
                .characterClass = Common::ECharacterClass::Knight,
                .level = level,
            }));
        }

        void KillExp(const int64_t playerId, const int32_t exp, std::vector<UnitId> loots = {})
        {
            ASSERT_NO_FATAL_FAILURE(GrantKillLoot(::KillLoot{.killer = Common::PlayerId{playerId},
                                                             .killerObject = Find(playerId), .loots = std::move(loots),
                                                             .exp = exp}));
        }

        [[nodiscard]] static Common::LevelInfo LevelOf(const Common::TaskRecord& task)
        {
            Common::LevelInfo next{};
            Common::LevelInfo prev{};
            Core::ByteReader reader(task.payload);
            reader >> next >> prev;
            EXPECT_TRUE(reader.IsValid());
            return next;
        }
    };

    TEST_F(ZoneFlowLevelTest, KillExpGoesToTheKillerInOneUnitOfWork)
    {
        ASSERT_NO_FATAL_FAILURE(EnterAt(1, 150.0f, 50.0f, Common::kStartLevel));
        _timelineEvents.clear();

        ASSERT_NO_FATAL_FAILURE(KillExp(1, 30));

        EXPECT_EQ(Find(1)->Get<LevelModel>().Get(), (Common::LevelInfo{.level = 1, .exp = 30}));
        const auto streams = EventsFor(1, PacketId::Z2WUnitOfWorkStream);
        ASSERT_EQ(streams.size(), 1u);
        const auto stream = streams[0].As<Common::Z2WUnitOfWorkStream>();
        ASSERT_EQ(stream.tasks.size(), 1u);
        EXPECT_EQ(stream.tasks[0].kind, static_cast<uint16_t>(Common::ETaskType::LevelUpdate));
        EXPECT_EQ(LevelOf(stream.tasks[0]), (Common::LevelInfo{.level = 1, .exp = 30}));
        const auto results = EventsFor(1, PacketId::Z2CTaskResult);
        ASSERT_EQ(results.size(), 1u);
        EXPECT_EQ(results[0].As<Common::Z2CTaskResult>().requestPacketId, 0);
        EXPECT_TRUE(EventsFor(1, PacketId::Z2CLevelUpNotify).empty());
    }

    TEST_F(ZoneFlowLevelTest, LevelUpRaisesMaxHpHealsAndTellsTheWatchers)
    {
        ASSERT_NO_FATAL_FAILURE(EnterAt(1, 150.0f, 50.0f, Common::kStartLevel));
        ASSERT_NO_FATAL_FAILURE(Enter(2, 155.0f, 50.0f));
        ASSERT_NO_FATAL_FAILURE(Tick());
        (void)Find(1)->Get<CombatComponent>().WLock()->TakeDamage(50, std::chrono::steady_clock::now());
        _timelineEvents.clear();

        ASSERT_NO_FATAL_FAILURE(KillExp(1, 120));

        EXPECT_EQ(Find(1)->Get<LevelModel>().Get(), (Common::LevelInfo{.level = 2, .exp = 20}));
        const auto hp = Find(1)->Get<CombatComponent>()->GetHpView();
        EXPECT_EQ(hp.maxHp, 165);
        EXPECT_EQ(hp.hp, 165) << "레벨 업은 가득 채운다";
        for (const int64_t watcher : {1, 2})
        {
            const auto notifies = EventsFor(watcher, PacketId::Z2CLevelUpNotify);
            ASSERT_EQ(notifies.size(), 1u) << watcher;
            const auto notify = notifies[0].As<Common::Z2CLevelUpNotify>();
            EXPECT_EQ(notify.unitId, UnitId{1});
            EXPECT_EQ(notify.level, 2);
            EXPECT_EQ(notify.hp, 165);
            EXPECT_EQ(notify.maxHp, 165);
        }
        const auto ids = IdsFor(1);
        const auto result = std::ranges::find(ids, PacketId::Z2CTaskResult);
        const auto notify = std::ranges::find(ids, PacketId::Z2CLevelUpNotify);
        EXPECT_LT(result - ids.begin(), notify - ids.begin()) << "커밋(결과)이 먼저, 통지는 그 뒤";

        ASSERT_NO_FATAL_FAILURE(Enter(3, 158.0f, 50.0f));
        ASSERT_NO_FATAL_FAILURE(Tick());
        bool hasSeenLevel = false;
        for (const auto& event : EventsFor(3, PacketId::Z2CUnitAppear))
        {
            for (const auto& info : event.As<Common::Z2CUnitAppear>().units)
            {
                if (info.unitId == UnitId{1})
                {
                    hasSeenLevel = true;
                    EXPECT_EQ(info.level, 2) << "출현 통지에 지금 레벨";
                    EXPECT_EQ(info.maxHp, 165);
                }
            }
        }
        EXPECT_TRUE(hasSeenLevel);
    }

    // 따로 여는 이유: 룻 예외가 경험치를 되돌리지 않게.
    TEST_F(ZoneFlowLevelTest, ExpAndLootAreSeparateUnitsOfWorkExpFirst)
    {
        ASSERT_NO_FATAL_FAILURE(EnterAt(1, 150.0f, 50.0f, Common::kStartLevel));
        const auto gold = AddLoot(151.0f, 50.0f, Common::kNoItem, 5);
        _timelineEvents.clear();

        ASSERT_NO_FATAL_FAILURE(KillExp(1, 10, {gold}));

        const auto streams = EventsFor(1, PacketId::Z2WUnitOfWorkStream);
        ASSERT_EQ(streams.size(), 2u);
        EXPECT_EQ(streams[0].As<Common::Z2WUnitOfWorkStream>().tasks.at(0).kind,
                  static_cast<uint16_t>(Common::ETaskType::LevelUpdate));
        EXPECT_EQ(streams[1].As<Common::Z2WUnitOfWorkStream>().tasks.at(0).kind,
                  static_cast<uint16_t>(Common::ETaskType::CurrencyUpdate));
        EXPECT_EQ(Find(1)->Get<CurrencyModel>().Get(ECurrencyType::Gold), 5);
    }

    TEST_F(ZoneFlowLevelTest, MaxLevelKillerSendsNothing)
    {
        ASSERT_NO_FATAL_FAILURE(EnterAt(1, 150.0f, 50.0f, Common::LevelInfo{.level = 10, .exp = 0}));
        EXPECT_EQ(Find(1)->Get<CombatComponent>()->GetHpView().maxHp, 300) << "레벨 10 = 기사 150 x 200%";
        _timelineEvents.clear();

        ASSERT_NO_FATAL_FAILURE(KillExp(1, 500));

        EXPECT_EQ(Find(1)->Get<LevelModel>().Get(), (Common::LevelInfo{.level = 10, .exp = 0}));
        EXPECT_TRUE(_timelineEvents.empty());
    }

    // 전투 칸(최대 HP·보이는 레벨)은 레벨의 사본이라 되돌리기를 빠뜨리기 쉽다.
    TEST_F(ZoneFlowLevelTest, RollbackRestoresTheLevelAndTheCombatSlot)
    {
        ASSERT_NO_FATAL_FAILURE(EnterAt(1, 150.0f, 50.0f, Common::LevelInfo{.level = 1, .exp = 90}));
        const auto player = Find(1);
        (void)player->Get<CombatComponent>().WLock()->TakeDamage(30, std::chrono::steady_clock::now());
        _timelineEvents.clear();

        EXPECT_THROW(
            {
                ZoneUnitOfWork unitOfWork(player.get());
                ASSERT_EQ(player->Get<LevelModel>().AddExp(20, unitOfWork), 1);
                (void)PlayerLevel::ApplyLevelStats(*player, true);
                throw std::runtime_error("커밋 전 예외");
            },
            std::runtime_error);
        ASSERT_NO_FATAL_FAILURE(Drain());

        EXPECT_EQ(player->Get<LevelModel>().Get(), (Common::LevelInfo{.level = 1, .exp = 90}));
        const auto hp = player->Get<CombatComponent>()->GetHpView();
        EXPECT_EQ(hp.maxHp, 150);
        EXPECT_EQ(hp.hp, 150) << "되돌리기는 최대 HP 를 줄이며 넘친 HP 만 깎는다(채운 HP 는 남는다)";
        EXPECT_EQ(player->Get<CombatComponent>()->GetAppearView().level, 1);
        EXPECT_TRUE(EventsFor(1, PacketId::Z2WUnitOfWorkStream).empty());
    }

    // 레벨 5 attack_pct 120%: 베기 20 -> 24.
    TEST_F(ZoneFlowLevelTest, AttackDamageScalesWithTheLevelAndSnapshotCarriesIt)
    {
        ASSERT_NO_FATAL_FAILURE(EnterAt(1, 150.0f, 50.0f, Common::LevelInfo{.level = 5, .exp = 77}));
        const auto snapshots = EventsFor(1, PacketId::Z2CPlayerSnapshot);
        ASSERT_EQ(snapshots.size(), 1u);
        EXPECT_EQ(snapshots[0].As<Common::Z2CPlayerSnapshot>().level, (Common::LevelInfo{.level = 5, .exp = 77}));
        EXPECT_EQ(Find(1)->Get<CombatComponent>()->GetHpView().maxHp, 210) << "기사 150 x 140%";

        const UnitId monsterId{Core::Ruid::Create()};
        (void)_zone->Units().TryAddUnit(
            std::make_shared<Monster>(monsterId, _zone->GetZoneId(), Common::Position{152.0f, 50.0f}, kMonsterSpec));
        ASSERT_NO_FATAL_FAILURE(Tick());
        _timelineEvents.clear();

        ASSERT_NO_FATAL_FAILURE(
            FromWorld(1, PacketId::C2ZAttack,
                      Common::ToBytes(Common::C2ZAttack{.target = monsterId, .skill = TestSupport::kMeleeSkill,
                                                         .aimDir = {.x = 1.0f, .y = 0.0f}})));
        ASSERT_NO_FATAL_FAILURE(Tick());

        bool hasSeenHit = false;
        for (const auto& event : EventsFor(1, PacketId::Z2CAttackNotify))
        {
            const auto notify = event.As<Common::Z2CAttackNotify>();
            if (notify.attacker == UnitId{1})
            {
                hasSeenHit = true;
                EXPECT_EQ(notify.damage, 24);
            }
        }
        EXPECT_TRUE(hasSeenHit);
    }

    // 롤백된 레벨 업은 알리지 않는다: 블록이 끝났다는 것은 커밋이 성공했다는 뜻이 아니다.
    TEST_F(ZoneFlowLevelTest, LevelUpNotifyIsNotSentWhenTheCommitRollsBack)
    {
        ASSERT_NO_FATAL_FAILURE(EnterAt(1, 150.0f, 50.0f, Common::kStartLevel));
        ASSERT_NO_FATAL_FAILURE(Enter(2, 155.0f, 50.0f));
        ASSERT_NO_FATAL_FAILURE(Tick());
        _timelineEvents.clear();

        {
            const FaultHookGuard hook([](const FaultPoint point) {
                if (point == FaultPoint::BeforeMakeTaskRecords)
                {
                    throw std::bad_alloc();
                }
            });
            ASSERT_NO_FATAL_FAILURE(KillExp(1, 120));
        }

        EXPECT_EQ(Find(1)->Get<LevelModel>().Get(), Common::kStartLevel) << "롤백으로 레벨은 그대로다";
        EXPECT_EQ(Find(1)->Get<CombatComponent>()->GetHpView().maxHp, 150) << "전투 칸도 되돌렸다";
        EXPECT_TRUE(EventsFor(1, PacketId::Z2CLevelUpNotify).empty()) << "되돌린 레벨 업을 알리면 안 된다";
        EXPECT_TRUE(EventsFor(2, PacketId::Z2CLevelUpNotify).empty()) << "둘레 사람도 받으면 안 된다";
    }

    // 커밋이 롤백되면 룻은 바닥에 남는다(지갑 + 바닥 = 처음 값). 커밋된 뒤에야 컨테이너에서 뺀다.
    TEST_F(ZoneFlowKillLootTest, PickupRolledBackByTheCommitLeavesTheLootOnTheGround)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f));
        const auto gold = AddLoot(151.0f, 50.0f, Common::kNoItem, 5);
        _timelineEvents.clear();

        {
            const FaultHookGuard hook([](const FaultPoint point) {
                if (point == FaultPoint::BeforeMakeTaskRecords)
                {
                    throw std::bad_alloc();
                }
            });
            ASSERT_NO_FATAL_FAILURE(FromWorld(1, Common::C2ZPickup{.loot = gold}));
        }

        EXPECT_EQ(Find(1)->Get<CurrencyModel>().Get(ECurrencyType::Gold), 0) << "지갑은 롤백됐다";
        const auto loot = _zone->Units().FindUnit(gold);
        ASSERT_NE(loot, nullptr) << "그러면 룻은 바닥에 남아야 한다";
        EXPECT_FALSE(loot->Get<LootComponent>()->IsTaken()) << "다시 주울 수 있다";

        ASSERT_NO_FATAL_FAILURE(FromWorld(1, Common::C2ZPickup{.loot = gold}));
        EXPECT_EQ(Find(1)->Get<CurrencyModel>().Get(ECurrencyType::Gold), 5);
        EXPECT_EQ(_zone->Units().FindUnit(gold), nullptr) << "커밋된 줍기는 룻을 뺀다";
    }
}
