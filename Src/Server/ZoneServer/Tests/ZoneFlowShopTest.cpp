#include "ZoneFlowHarness.h"

// 상점 사기·팔기와 물약. 받침은 ZoneFlowHarness.h.
namespace
{
    using namespace ZoneFlow;

    // ── 상점·물약·MP(Docs/npc-shop.html) ─────────────────────────────────────

    // 존 2(세계 x 100~200, y 0~100)의 상점 NPC 1 은 존 안 (50, 50) = 세계 (150, 50). NPC 2 는 마을 사람, NPC 3 은 존 1 의 상점.
    // 아이템 6 은 상점이 사지 않는다(sell_price 0). 기술 7(반사 처치)은 MP 25 를 쓰게 바꿔 둔다.
    class ZoneFlowShopTest : public ZoneFlowTest
    {
    protected:
        static constexpr std::string_view kZonesCsv = "id,column,row,size\n1,0,0,100\n2,1,0,100\n";
        static constexpr std::string_view kItemsCsv =
            "id,item_type,stackable,hp,mp,buy_price,sell_price\n"
            "1,material,1,0,0,0,2\n2,material,1,0,0,0,3\n3,material,1,0,0,0,4\n"
            "4,potion,1,50,0,20,5\n5,potion,1,0,30,25,6\n6,material,1,0,0,0,0\n";
        static constexpr std::string_view kNpcsCsv =
            "id,zone,x,y,role\n1,2,50,50,shop\n2,2,60,50,villager\n3,1,50,50,shop\n";
        static constexpr std::string_view kShopCsv = "id,npc_id,item_id\n1,1,4\n2,1,5\n3,3,4\n";
        // 기사 max_mp 20(반사 25 를 못 쓴다), 마법사 30.
        static constexpr std::string_view kClassesCsv =
            "id,key,hp,move_speed,basic_skills,skills,max_mp,hp_regen,mp_regen\n"
            "1,knight,150,30,1,2|3|7,20,4,1\n"
            "2,mage,90,27,4,5|6|7,30,2,2\n"
            "3,archer,110,30,6,,0,3,0\n";
        static constexpr std::string_view kSkillsCsv =
            "id,key,name,shape,origin,range,size,angle,width,cast_ms,cooldown_ms,damage,projectile_speed,max_targets,"
            "effect,duration_ms,mp_cost,hit_times_ms\n"
            "1,knight_slash,베기,single,target,5,0,0,0,0,600,20,0,1,none,0,0,0\n"
            "2,knight_cleave,휩쓸기,fan,self,6,7,120,0,300,4000,24,0,5,none,0,2,0\n"
            "3,knight_thrust,관통 찌르기,line,self,10,10,0,3,500,6000,30,0,4,none,0,3,0\n"
            "4,mage_bolt,마력탄,single,target,20,0,0,0,0,1000,15,40,1,none,0,0,0\n"
            "5,mage_flame,화염 폭발,circle,target,14,6,0,0,1000,6000,22,0,8,none,0,3,0\n"
            "6,mage_lance,번개 창,line,self,18,18,0,2.5,600,5000,18,0,6,none,0,2,0\n"
            "7,reflect_kill,반사 처치,self,self,0,0,0,0,0,30000,0,0,1,reflect_kill,15000,25,0\n";

        static constexpr float kNpcX = 150.0f;
        static constexpr float kNpcY = 50.0f;

        ZoneFlowShopTest()
        {
            GameData::LoadFromText(kZonesCsv, TestSupport::kTestMonstersCsv, TestSupport::kTestSpawnsCsv, kClassesCsv,
                                   kSkillsCsv, GameData::kFlatLevelsCsv, kItemsCsv, kNpcsCsv, kShopCsv);
        }

        void EnterWith(const int64_t playerId, const float x, const int64_t gold, std::vector<Common::ItemInfo> items,
                       const Common::ECharacterClass characterClass = Common::ECharacterClass::Knight)
        {
            Common::W2ZEnterZone enter{
                .head = Common::W2ZEnterZoneHead{.zoneId = _zone->GetZoneId(), .x = x, .y = kNpcY},
                .characterClass = characterClass};
            enter.currencies.push_back(Common::CurrencyInfo{ECurrencyType::Gold, gold});
            enter.items = std::move(items);
            ASSERT_NO_FATAL_FAILURE(FromWorld(playerId, enter));
            _timelineEvents.clear();
        }

        [[nodiscard]] int64_t Gold(const int64_t playerId) const
        {
            return Find(playerId)->Get<CurrencyModel>().Get(ECurrencyType::Gold);
        }

        template <typename TResult>
        [[nodiscard]] TResult OnlyResult(const int64_t playerId) const
        {
            const auto results = EventsFor(playerId, TResult::kPacketId);
            EXPECT_EQ(results.size(), 1u);
            return results.empty() ? TResult{} : results.back().template As<TResult>();
        }

        [[nodiscard]] int32_t Buy(const uint16_t npcId, const uint16_t templateId, const int32_t count)
        {
            _timelineEvents.clear();
            FromWorld(1, Common::C2ZNpcShopBuy{.npcId = npcId, .templateId = templateId, .count = count});
            return OnlyResult<Common::Z2CNpcShopBuyResult>(1).errorCode;
        }

        [[nodiscard]] Common::Z2CNpcShopSellResult Sell(const Common::ItemId itemId, const int32_t count)
        {
            _timelineEvents.clear();
            FromWorld(1, Common::C2ZNpcShopSell{.itemId = itemId, .count = count});
            return OnlyResult<Common::Z2CNpcShopSellResult>(1);
        }

        [[nodiscard]] Common::Z2CItemUseResult Use(const Common::ItemId itemId)
        {
            _timelineEvents.clear();
            FromWorld(1, Common::C2ZItemUse{.itemId = itemId});
            return OnlyResult<Common::Z2CItemUseResult>(1);
        }

        [[nodiscard]] static int32_t Code(const EErrorCode code) { return static_cast<int32_t>(code); }
    };

    TEST_F(ZoneFlowShopTest, BuyTakesGoldAddsPotionsAndTheResultComesAfterTheTaskResult)
    {
        ASSERT_NO_FATAL_FAILURE(EnterWith(1, kNpcX + 2.0f, 100, {}));

        EXPECT_EQ(Buy(1, 4, 3), 0);
        EXPECT_EQ(Gold(1), 40) << "HP 물약 20 x 3";
        EXPECT_EQ(Find(1)->Get<BagModel>().CountOf(Common::ItemTemplateId{4}), 3);

        const auto ids = IdsFor(1);
        const auto task = std::ranges::find(ids, PacketId::Z2CTaskResult);
        const auto result = std::ranges::find(ids, PacketId::Z2CNpcShopBuyResult);
        ASSERT_NE(task, ids.end());
        ASSERT_NE(result, ids.end());
        EXPECT_LT(task, result) << "결과를 받은 클라이언트가 바뀐 가방을 이미 갖고 있게";
        const auto taskResult = EventsFor(1, PacketId::Z2CTaskResult).front().As<Common::Z2CTaskResult>();
        EXPECT_EQ(taskResult.tasks.size(), 2u) << "묶음 추가 + 골드 감소가 한 작업 단위";

        const auto buy = OnlyResult<Common::Z2CNpcShopBuyResult>(1);
        EXPECT_EQ(buy.npcId, 1);
        EXPECT_EQ(buy.templateId, 4);
        EXPECT_EQ(buy.count, 3);
    }

    TEST_F(ZoneFlowShopTest, BuyIsRefusedForTheWrongNpcFarAwayUnsoldItemsBadCountsAndShortGold)
    {
        ASSERT_NO_FATAL_FAILURE(EnterWith(1, kNpcX + 2.0f, 30, {}));

        EXPECT_EQ(Buy(2, 4, 1), Code(EErrorCode::NpcNotFound)) << "마을 사람은 상점이 아니다";
        EXPECT_EQ(Buy(3, 4, 1), Code(EErrorCode::NpcNotFound)) << "다른 존의 상점";
        EXPECT_EQ(Buy(99, 4, 1), Code(EErrorCode::NpcNotFound)) << "없는 NPC";
        EXPECT_EQ(Buy(1, 1, 1), Code(EErrorCode::ShopItemNotSold)) << "이 NPC 가 팔지 않는 아이템";
        EXPECT_EQ(Buy(1, 4, 0), Code(EErrorCode::InvalidItemCount));
        EXPECT_EQ(Buy(1, 4, Common::kMaxShopBuyCount + 1), Code(EErrorCode::InvalidItemCount));
        EXPECT_EQ(Buy(1, 4, 2), Code(EErrorCode::NotEnoughCurrency)) << "40 > 30";
        EXPECT_EQ(Find(1)->Get<BagModel>().GetStackCount(), 0u) << "골드가 모자라면 먼저 넣은 묶음을 되돌린다";
        EXPECT_EQ(Gold(1), 30);

        ASSERT_NO_FATAL_FAILURE(EnterWith(2, kNpcX + Common::kNpcShopRange + 1.0f, 100, {}));
        _timelineEvents.clear();
        ASSERT_NO_FATAL_FAILURE(FromWorld(2, Common::C2ZNpcShopBuy{.npcId = 1, .templateId = 4, .count = 1}));
        EXPECT_EQ(OnlyResult<Common::Z2CNpcShopBuyResult>(2).errorCode, Code(EErrorCode::NpcTooFar));
        EXPECT_EQ(Gold(2), 100);
    }

    TEST_F(ZoneFlowShopTest, BuyIntoAFullBagKeepsTheGold)
    {
        std::vector<Common::ItemInfo> fullBagItems;
        for (int64_t index = 0; index < static_cast<int64_t>(Common::kMaxBagSlots); ++index)
        {
            fullBagItems.push_back(
                Common::ItemInfo{Common::ItemId{9000 + index}, Common::ItemTemplateId{1}, ZoneLimits{}.maxItemStack});
        }
        ASSERT_NO_FATAL_FAILURE(EnterWith(1, kNpcX, 100, std::move(fullBagItems)));

        EXPECT_EQ(Buy(1, 5, 1), Code(EErrorCode::BagFull));
        EXPECT_EQ(Gold(1), 100);
    }

    TEST_F(ZoneFlowShopTest, SellingPartOfAStackChangesTheCountAndSellingTheRestDeletesIt)
    {
        const Common::ItemId fur{9001};
        ASSERT_NO_FATAL_FAILURE(EnterWith(1, kNpcX + 40.0f, 0,
                                          {Common::ItemInfo{fur, Common::ItemTemplateId{2}, 5},
                                           Common::ItemInfo{Common::ItemId{9002}, Common::ItemTemplateId{6}, 1}}));

        const auto part = Sell(fur, 2);
        EXPECT_EQ(part.errorCode, 0) << "파는 곳은 NPC 거리를 보지 않는다";
        EXPECT_EQ(part.gold, 6) << "털가죽 3 x 2";
        EXPECT_EQ(Gold(1), 6);
        EXPECT_EQ(Find(1)->Get<BagModel>().Find(fur)->count, 3);

        EXPECT_EQ(Sell(fur, 4).errorCode, Code(EErrorCode::InvalidItemCount)) << "가진 수보다 많이";
        EXPECT_EQ(Sell(fur, 0).errorCode, Code(EErrorCode::InvalidItemCount));

        const auto rest = Sell(fur, 3);
        EXPECT_EQ(rest.errorCode, 0);
        EXPECT_EQ(Gold(1), 15);
        EXPECT_EQ(Find(1)->Get<BagModel>().Find(fur), nullptr);
        const auto taskResult = EventsFor(1, PacketId::Z2CTaskResult).front().As<Common::Z2CTaskResult>();
        EXPECT_TRUE(std::ranges::any_of(taskResult.tasks, [](const Common::TaskRecord& record) {
            return record.kind == static_cast<uint16_t>(Common::ETaskType::ItemDel);
        })) << "다 팔면 묶음 삭제(ItemDel)";

        const auto gone = Sell(fur, 1);
        EXPECT_EQ(gone.errorCode, Code(EErrorCode::ItemNotFound));
        EXPECT_EQ(gone.gold, 0);
        EXPECT_EQ(Sell(Common::ItemId{9002}, 1).errorCode, Code(EErrorCode::ItemNotSellable));
        EXPECT_EQ(Gold(1), 15);
    }

    TEST_F(ZoneFlowShopTest, PotionHealsTellsTheNeighboursAndTheLastOneDeletesTheStack)
    {
        const Common::ItemId hpPotion{9001};
        const Common::ItemId mpPotion{9002};
        ASSERT_NO_FATAL_FAILURE(EnterWith(1, kNpcX, 0,
                                          {Common::ItemInfo{hpPotion, Common::ItemTemplateId{4}, 1},
                                           Common::ItemInfo{mpPotion, Common::ItemTemplateId{5}, 2},
                                           Common::ItemInfo{Common::ItemId{9003}, Common::ItemTemplateId{1}, 1}},
                                          Common::ECharacterClass::Mage));
        // 90 -> 10
        (void)Find(1)->Get<CombatComponent>().WLock()->TakeDamage(80, std::chrono::steady_clock::now());

        const auto used = Use(hpPotion);
        EXPECT_EQ(used.errorCode, 0);
        EXPECT_EQ(used.templateId, 4);
        EXPECT_EQ(Find(1)->Get<CombatComponent>()->GetHp(), 60) << "50 찬다";
        EXPECT_EQ(Find(1)->Get<BagModel>().Find(hpPotion), nullptr) << "마지막 하나면 묶음이 지워진다";
        const auto hpEvents = EventsFor(1, PacketId::Z2CHpNotify);
        ASSERT_EQ(hpEvents.size(), 1u) << "둘레(자기 포함)에 HP 통지";
        EXPECT_EQ(hpEvents[0].As<Common::Z2CHpNotify>().hp, 60);
        EXPECT_EQ(hpEvents[0].As<Common::Z2CHpNotify>().maxHp, 90);

        // 기술로 MP 를 쓴 뒤 MP 물약.
        ASSERT_NO_FATAL_FAILURE(FromWorld(1, Common::C2ZAttack{.target = UnitId{}, .skill = Common::SkillId{7},
                                                              .aimDir = {.x = 1.0f, .y = 0.0f}}));
        ASSERT_EQ(Find(1)->Get<CombatComponent>()->GetMpView().mp, 5);
        const auto mp = Use(mpPotion);
        EXPECT_EQ(mp.errorCode, 0);
        EXPECT_EQ(Find(1)->Get<CombatComponent>()->GetMpView().mp, 30) << "30 을 넘게 차지 않는다";
        EXPECT_EQ(Find(1)->Get<BagModel>().Find(mpPotion)->count, 1);
        const auto mpEvents = EventsFor(1, PacketId::Z2CMpNotify);
        ASSERT_EQ(mpEvents.size(), 1u);
        EXPECT_EQ(mpEvents[0].As<Common::Z2CMpNotify>().mp, 30);

        EXPECT_EQ(Use(Common::ItemId{9003}).errorCode, Code(EErrorCode::ItemNotUsable)) << "재료는 먹지 못한다";
        EXPECT_EQ(Use(Common::ItemId{12345}).errorCode, Code(EErrorCode::ItemNotFound));
    }

    TEST_F(ZoneFlowShopTest, DeadPlayerCannotDrinkAndTheDeletedStackComesBack)
    {
        const Common::ItemId potion{9001};
        ASSERT_NO_FATAL_FAILURE(EnterWith(1, kNpcX, 0, {Common::ItemInfo{potion, Common::ItemTemplateId{4}, 1}}));
        (void)Find(1)->Get<CombatComponent>().WLock()->TakeDamage(100'000, std::chrono::steady_clock::now());

        const auto used = Use(potion);
        EXPECT_EQ(used.errorCode, Code(EErrorCode::ItemUserDead));
        EXPECT_EQ(used.templateId, 0);
        const auto* const back = Find(1)->Get<BagModel>().Find(potion);
        ASSERT_NE(back, nullptr) << "묶음 삭제(ItemDel)를 되돌려 같은 itemId 로 살아난다";
        EXPECT_EQ(back->count, 1);
        EXPECT_EQ(back->templateId, Common::ItemTemplateId{4});
        EXPECT_EQ(Find(1)->Get<CombatComponent>()->GetHp(), 0);
    }

    // 하나도 차지 않을 물약은 거절하고 물약을 돌려준다(가득 찬 HP 에 HP 물약, 가득 찬 MP 에 MP 물약).
    TEST_F(ZoneFlowShopTest, PotionThatWouldFillNothingIsRefusedAndKept)
    {
        const Common::ItemId hpPotion{9001};
        const Common::ItemId mpPotion{9002};
        ASSERT_NO_FATAL_FAILURE(EnterWith(1, kNpcX, 0,
                                          {Common::ItemInfo{hpPotion, Common::ItemTemplateId{4}, 1},
                                           Common::ItemInfo{mpPotion, Common::ItemTemplateId{5}, 2}},
                                          Common::ECharacterClass::Mage));

        const auto fullHp = Use(hpPotion);
        EXPECT_EQ(fullHp.errorCode, Code(EErrorCode::ItemNoEffect));
        EXPECT_EQ(fullHp.templateId, 0);
        ASSERT_NE(Find(1)->Get<BagModel>().Find(hpPotion), nullptr) << "마지막 하나도 지우지 않는다";
        EXPECT_EQ(Find(1)->Get<BagModel>().Find(hpPotion)->count, 1);
        EXPECT_TRUE(EventsFor(1, PacketId::Z2WUnitOfWorkStream).empty()) << "World·DB 로 아무것도 가지 않는다";
        EXPECT_TRUE(EventsFor(1, PacketId::Z2CHpNotify).empty());

        EXPECT_EQ(Use(mpPotion).errorCode, Code(EErrorCode::ItemNoEffect));
        EXPECT_EQ(Find(1)->Get<BagModel>().Find(mpPotion)->count, 2);

        // HP 가 조금이라도 비면 먹는다(MP 가 가득이어도 HP 물약은 HP 만 본다).
        (void)Find(1)->Get<CombatComponent>().WLock()->TakeDamage(1, std::chrono::steady_clock::now());
        EXPECT_EQ(Use(hpPotion).errorCode, 0);
        EXPECT_EQ(Find(1)->Get<CombatComponent>()->GetHp(), 90);
    }

    // 판정 앞 바이트 단계 실패(TaskWriteFailed)는 사기·팔기·먹기 모두 되돌린다.
    TEST_F(ZoneFlowShopTest, TaskWriteFailureRollsBackBuy)
    {
        ASSERT_NO_FATAL_FAILURE(EnterWith(1, kNpcX, 100, {}));
        const FaultHookGuard hook([](const FaultPoint point) {
            if (point == FaultPoint::BeforeWorldStreamBytes)
            {
                throw std::bad_alloc();
            }
        });
        StdoutCapture capture;
        const auto errorCode = Buy(1, 4, 2);
        (void)capture.Take();
        EXPECT_EQ(errorCode, Code(EErrorCode::TaskWriteFailed));
        EXPECT_EQ(Gold(1), 100);
        EXPECT_EQ(Find(1)->Get<BagModel>().GetStackCount(), 0u);
        EXPECT_TRUE(EventsFor(1, PacketId::Z2WUnitOfWorkStream).empty());
    }

    TEST_F(ZoneFlowShopTest, TaskWriteFailureRollsBackSellingAndTheDeletedStackComesBackWithTheSameId)
    {
        const Common::ItemId fur{9001};
        ASSERT_NO_FATAL_FAILURE(EnterWith(1, kNpcX, 7, {Common::ItemInfo{fur, Common::ItemTemplateId{2}, 5}}));
        const FaultHookGuard hook([](const FaultPoint point) {
            if (point == FaultPoint::BeforeTaskResultBytes)
            {
                throw std::bad_alloc();
            }
        });
        StdoutCapture capture;
        const auto all = Sell(fur, 5);
        const auto part = Sell(fur, 2);
        (void)capture.Take();

        EXPECT_EQ(all.errorCode, Code(EErrorCode::TaskWriteFailed));
        EXPECT_EQ(all.gold, 0) << "되돌렸으면 받은 골드는 0";
        EXPECT_EQ(part.errorCode, Code(EErrorCode::TaskWriteFailed));
        EXPECT_EQ(part.gold, 0);
        const auto* const back = Find(1)->Get<BagModel>().Find(fur);
        ASSERT_NE(back, nullptr) << "다 판 묶음(ItemDel)이 같은 itemId 로 살아난다";
        EXPECT_EQ(back->count, 5);
        EXPECT_EQ(back->templateId, Common::ItemTemplateId{2});
        EXPECT_EQ(Gold(1), 7);
        EXPECT_TRUE(EventsFor(1, PacketId::Z2WUnitOfWorkStream).empty());
    }

    // HP 는 저장하지 않는 값이라 판정 앞 실패에도 되돌리지 않는다(문서의 의도). 물약은 돌아온다.
    // 실패여도 찬 HP 를 알린다: 가득 찼다면 회복 통지가 더 없어 화면이 물약 전 값에 남는다.
    TEST_F(ZoneFlowShopTest, TaskWriteFailureReturnsThePotionButKeepsTheHeal)
    {
        const Common::ItemId potion{9001};
        ASSERT_NO_FATAL_FAILURE(EnterWith(1, kNpcX, 0, {Common::ItemInfo{potion, Common::ItemTemplateId{4}, 1}}));
        // 150 -> 50
        (void)Find(1)->Get<CombatComponent>().WLock()->TakeDamage(100, std::chrono::steady_clock::now());
        const FaultHookGuard hook([](const FaultPoint point) {
            if (point == FaultPoint::BeforeWorldStreamBytes)
            {
                throw std::bad_alloc();
            }
        });
        StdoutCapture capture;
        const auto used = Use(potion);
        (void)capture.Take();

        EXPECT_EQ(used.errorCode, Code(EErrorCode::TaskWriteFailed));
        EXPECT_EQ(used.templateId, 0);
        ASSERT_NE(Find(1)->Get<BagModel>().Find(potion), nullptr);
        EXPECT_EQ(Find(1)->Get<BagModel>().Find(potion)->count, 1);
        EXPECT_EQ(Find(1)->Get<CombatComponent>()->GetHp(), 100) << "찬 HP 는 그대로";
        const auto hpEvents = EventsFor(1, PacketId::Z2CHpNotify);
        ASSERT_EQ(hpEvents.size(), 1u) << "실패여도 찬 HP 는 알린다";
        EXPECT_EQ(hpEvents[0].As<Common::Z2CHpNotify>().hp, 100);
    }
}
