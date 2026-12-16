#include "ZoneFlowHarness.h"

// 작업 단위 커밋·롤백, 퇴장 이유, 존 이동·이동 검증과 되돌아온 입장. 받침은 ZoneFlowHarness.h.
namespace
{
    using namespace ZoneFlow;

    // ── 1. 마지막 줍기 직후 퇴장(존 쪽) ──────────────────────────────────────────

    TEST_F(ZoneFlowTest, LastPickupGoesToWorldBeforeTheLeaveDone)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 120.0f, 50.0f));
        const UnitId loot{Core::Ruid::Create()};
        (void)_zone->Units().AddUnit(std::make_shared<Loot>(loot, _zone->GetZoneId(), Common::Position{121.0f, 50.0f},
                                                            Common::ItemTemplateId{2}, 1));

        ASSERT_NO_FATAL_FAILURE(FromWorld(1, PacketId::C2ZPickup, Common::ToBytes(Common::C2ZPickup{.loot = loot})));
        ASSERT_NO_FATAL_FAILURE(Leave(1, Common::ELeaveReason::Disconnect));

        EXPECT_FALSE(Find(1)) << "퇴장 지시로 존에서 빠진다";
        const auto ids = IdsFor(1);
        const auto unitOfWork = std::ranges::find(ids, PacketId::Z2WUnitOfWorkStream);
        const auto leaveDone = std::ranges::find(ids, PacketId::Z2WLeaveZoneDone);
        ASSERT_NE(unitOfWork, ids.end()) << "줍기 결과가 World 로 나간다";
        ASSERT_NE(leaveDone, ids.end());
        EXPECT_LT(unitOfWork, leaveDone) << "줍기 UoW 가 퇴장 완료보다 먼저";
        EXPECT_EQ(std::ranges::count(ids, PacketId::Z2WLeaveZoneDone), 1);
        EXPECT_EQ(EventsFor(1, PacketId::Z2WLeaveZoneDone).front().As<Common::Z2WLeaveZoneDone>().zoneId,
                  _zone->GetZoneId());

        // 퇴장 뒤에 늦게 온 같은 사람의 요청은 아무것도 만들지 않는다.
        const auto before = _timelineEvents.size();
        ASSERT_NO_FATAL_FAILURE(FromWorld(1, PacketId::C2ZPickup, Common::ToBytes(Common::C2ZPickup{.loot = loot})));
        EXPECT_EQ(_timelineEvents.size(), before);
    }

    // 우편 제목 70000 바이트 = uint16 길이 상한을 넘겨 태스크 바이트 만들기를 일부러 실패시킨다.
    TEST_F(ZoneFlowTest, TaskWriteFailureRollsBackTheWholeUnitOfWork)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f, 250));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        _timelineEvents.clear();

        {
            ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
            ASSERT_EQ(player->Get<CurrencyModel>().DecCurrency(ECurrencyType::Gold, 100, unitOfWork),
                      EErrorCode::Success);
            ASSERT_EQ(player->Get<MailModel>().WLock()->AddMail(
                          Common::MailInfo{Common::MailId{}, std::string(70000, 'T'), "b", 1, 2},
                          ZoneLimits{}.maxMailCount, unitOfWork),
                      EErrorCode::Success);
        }
        ASSERT_NO_FATAL_FAILURE(Drain());

        EXPECT_EQ(player->Get<CurrencyModel>().Get(ECurrencyType::Gold), 250) << "골드 차감도 되돌린다";
        EXPECT_EQ(player->Get<MailModel>()->Count(), 0u) << "넣은 우편도 되돌린다";
        EXPECT_TRUE(EventsFor(1, PacketId::Z2WUnitOfWorkStream).empty()) << "World 로는 아무것도 가지 않는다";
        const auto results = EventsFor(1, PacketId::Z2CTaskResult);
        ASSERT_EQ(results.size(), 1u);
        const auto result = results[0].As<Common::Z2CTaskResult>();
        EXPECT_EQ(result.errorCode, static_cast<int32_t>(EErrorCode::TaskWriteFailed));
        EXPECT_TRUE(result.tasks.empty());
    }

    // 막는 버그: 예외가 소멸자 바깥 catch 로 빠져 골드 차감이 존 메모리에만 남고 클라이언트는 결과를 못 받았다.
    TEST_F(ZoneFlowTest, TaskWriteExceptionRollsBackTheWholeUnitOfWork)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f, 250));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        _timelineEvents.clear();

        {
            const FaultHookGuard hook([](const FaultPoint point) {
                if (point == FaultPoint::BeforeMakeTaskRecords)
                {
                    throw std::bad_alloc();
                }
            });
            ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
            ASSERT_EQ(player->Get<CurrencyModel>().DecCurrency(ECurrencyType::Gold, 100, unitOfWork),
                      EErrorCode::Success);
        }
        ASSERT_NO_FATAL_FAILURE(ExpectGoldBuyRolledBackWithTaskWriteFailed(*player));
    }

    // 막는 버그: 보내는 함수 안에서 직렬화하다 던져 바깥 catch 로 빠졌다(골드 차감이 존 메모리에만 남음).
    // 아직 아무것도 안 보냈으므로 되돌려도 World 와 어긋나지 않는다.
    TEST_F(ZoneFlowTest, WorldStreamBytesExceptionRollsBackBeforeAnythingIsSent)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f, 250));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        _timelineEvents.clear();

        {
            const FaultHookGuard hook([](const FaultPoint point) {
                if (point == FaultPoint::BeforeWorldStreamBytes)
                {
                    throw std::bad_alloc();
                }
            });
            ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
            ASSERT_EQ(player->Get<CurrencyModel>().DecCurrency(ECurrencyType::Gold, 100, unitOfWork),
                      EErrorCode::Success);
        }
        ASSERT_NO_FATAL_FAILURE(ExpectGoldBuyRolledBackWithTaskWriteFailed(*player));
    }

    // World 스트림을 먼저 보내도록 순서를 바꾸면 깨진다(World 만 받고 클라이언트는 오류).
    TEST_F(ZoneFlowTest, TaskResultBytesExceptionRollsBackBeforeAnythingIsSent)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f, 250));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        _timelineEvents.clear();

        {
            const FaultHookGuard hook([](const FaultPoint point) {
                if (point == FaultPoint::BeforeTaskResultBytes)
                {
                    throw std::bad_alloc();
                }
            });
            ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
            ASSERT_EQ(player->Get<CurrencyModel>().DecCurrency(ECurrencyType::Gold, 100, unitOfWork),
                      EErrorCode::Success);
        }
        ASSERT_NO_FATAL_FAILURE(ExpectGoldBuyRolledBackWithTaskWriteFailed(*player));
    }

    // 막는 버그: 상한 검사가 성공 판정 뒤라 World 스트림만 조용히 버려지고 클라이언트에는 성공이 갔다(World 와 갈림).
    // World 스트림 본문이 클라이언트 결과 본문보다 2바이트 커서, 상한을 World 스트림 본문 - 1 로 두면 World 스트림만 넘는다.
    TEST_F(ZoneFlowTest, WorldStreamOverTheSendLimitRollsBackInsteadOfSendingOnlyTheClientResult)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f, 350));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);

        // 같은 크기의 작업 단위를 한 번 성공시켜 두 본문 크기를 잰다.
        _timelineEvents.clear();
        {
            ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
            ASSERT_EQ(player->Get<CurrencyModel>().DecCurrency(ECurrencyType::Gold, 100, unitOfWork),
                      EErrorCode::Success);
        }
        const auto frames = _tap.Take(_worldSession);
        ASSERT_EQ(frames.size(), 2u);
        ASSERT_EQ(frames[0].packetId, PacketId::Z2WPlayerStream);
        ASSERT_EQ(frames[1].packetId, PacketId::Z2WRelay);
        const auto worldStreamBody = frames[0].payloadBytes.size();
        ASSERT_EQ(worldStreamBody, frames[1].payloadBytes.size() + 2) << "World 스트림 본문이 2바이트 크다";
        ASSERT_EQ(player->Get<CurrencyModel>().Get(ECurrencyType::Gold), 250);

        _worldSession = _tap.Make(static_cast<uint32_t>(worldStreamBody - 1));
        _worldLink.Set(_worldSession);
        _timelineEvents.clear();
        {
            ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
            ASSERT_EQ(player->Get<CurrencyModel>().DecCurrency(ECurrencyType::Gold, 100, unitOfWork),
                      EErrorCode::Success);
        }
        ASSERT_NO_FATAL_FAILURE(ExpectGoldBuyRolledBackWithTaskWriteFailed(*player));
    }

    // 막는 버그: 콜백을 보내기 앞에서 보호 없이 불러, 던지면 SendFrames 를 건너뛰었다(커밋이 존 메모리에만 남음).
    TEST_F(ZoneFlowTest, ThrowingOnCommittedStillSendsTheCommit)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f, 250));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        _timelineEvents.clear();

        std::string log;
        StdoutCapture capture;
        {
            ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
            EXPECT_EQ(player->Get<CurrencyModel>().DecCurrency(ECurrencyType::Gold, 100, unitOfWork),
                      EErrorCode::Success);
            unitOfWork.OnCommitted([] { throw std::bad_alloc(); });
        }
        log = capture.Take();
        ASSERT_NO_FATAL_FAILURE(Drain());

        ASSERT_NO_FATAL_FAILURE(ExpectGoldBuyCommittedAndSent(*player));
        EXPECT_NE(log.find("OnCommitted 콜백 예외"), std::string::npos) << log;
        EXPECT_EQ(log.find("ZoneUnitOfWork 결말 중 예외"), std::string::npos) << "바깥 catch 로 빠지지 않는다: " << log;
    }

    TEST_F(ZoneFlowTest, ThrowingOnCommittedDoesNotSkipTheLaterOnes)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f, 250));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        _timelineEvents.clear();

        std::vector<int32_t> calls;
        StdoutCapture capture;
        {
            ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
            EXPECT_EQ(player->Get<CurrencyModel>().DecCurrency(ECurrencyType::Gold, 100, unitOfWork),
                      EErrorCode::Success);
            unitOfWork.OnCommitted([&calls] { calls.push_back(1); });
            unitOfWork.OnCommitted([] { throw std::bad_alloc(); });
            unitOfWork.OnCommitted([&calls] { calls.push_back(3); });
        }
        (void)capture.Take();
        ASSERT_NO_FATAL_FAILURE(Drain());

        EXPECT_EQ(calls, (std::vector<int32_t>{1, 3}));
        ASSERT_NO_FATAL_FAILURE(ExpectGoldBuyCommittedAndSent(*player));
    }

    // 막는 버그: 콜백이 한 칸이라 두 번째가 첫 번째를 지웠다(같은 틱 작업 단위의 우편 미루기 풀기가 소리 없이 빠짐).
    TEST_F(ZoneFlowTest, EveryOnCommittedRunsInRegistrationOrder)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f, 250));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        _timelineEvents.clear();

        std::vector<int32_t> calls;
        {
            ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
            ASSERT_EQ(player->Get<CurrencyModel>().DecCurrency(ECurrencyType::Gold, 100, unitOfWork),
                      EErrorCode::Success);
            unitOfWork.OnCommitted([&calls] { calls.push_back(1); });
            unitOfWork.OnCommitted([&calls] { calls.push_back(2); });
        }
        ASSERT_NO_FATAL_FAILURE(Drain());

        EXPECT_EQ(calls, (std::vector<int32_t>{1, 2}));
        ASSERT_NO_FATAL_FAILURE(ExpectGoldBuyCommittedAndSent(*player));
    }

    TEST_F(ZoneFlowTest, RolledBackUnitOfWorkRunsNoOnCommitted)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f, 250));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);

        int32_t calls = 0;
        {
            ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
            ASSERT_EQ(player->Get<CurrencyModel>().DecCurrency(ECurrencyType::Gold, 100, unitOfWork),
                      EErrorCode::Success);
            unitOfWork.OnCommitted([&calls] { ++calls; });
            unitOfWork.OnCommitted([&calls] { ++calls; });
            unitOfWork.SetError(EErrorCode::MailNotFound);
        }
        EXPECT_EQ(calls, 0);
        EXPECT_EQ(player->Get<CurrencyModel>().Get(ECurrencyType::Gold), 250);
    }

    // 막는 버그: 콜백 vector 를 범위 for 로 돌던 중 콜백 안 push_back 이 재할당해 반복자가 무효화됐다(UB).
    TEST_F(ZoneFlowTest, OnCommittedRegisteredInsideACallbackRunsAfterTheCurrentOnes)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f, 250));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        _timelineEvents.clear();

        std::vector<int32_t> calls;
        {
            ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
            ASSERT_EQ(player->Get<CurrencyModel>().DecCurrency(ECurrencyType::Gold, 100, unitOfWork),
                      EErrorCode::Success);
            unitOfWork.OnCommitted([&calls, &unitOfWork] {
                calls.push_back(1);
                unitOfWork.OnCommitted([&calls, &unitOfWork] {
                    calls.push_back(3);
                    unitOfWork.OnCommitted([&calls] { calls.push_back(4); });
                });
            });
            unitOfWork.OnCommitted([&calls] { calls.push_back(2); });
        }
        ASSERT_NO_FATAL_FAILURE(Drain());

        EXPECT_EQ(calls, (std::vector<int32_t>{1, 2, 3, 4}));
        ASSERT_NO_FATAL_FAILURE(ExpectGoldBuyCommittedAndSent(*player));
    }

    // 보낼 것이 없어 일찍 끝나는 길(IsEmpty)이 콜백보다 앞에 오면 깨진다.
    TEST_F(ZoneFlowTest, OnCommittedRunsForASuccessfulUnitOfWorkWithoutTasks)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f, 250));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        _timelineEvents.clear();

        int32_t calls = 0;
        {
            ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
            unitOfWork.OnCommitted([&calls] { ++calls; });
        }
        ASSERT_NO_FATAL_FAILURE(Drain());

        EXPECT_EQ(calls, 1);
        EXPECT_TRUE(_timelineEvents.empty()) << "바꾼 것이 없어 보낼 것도 없다";
    }

    // ── 4. 퇴장 이유 -> 표시 ─────────────────────────────────────────────────────
    // 존 2(x 100~200) 경계 너머(x 96)로 걸어 존 이동을 신고한 사람이 빠진다.

    class ZoneFlowLeaveReasonTest : public ZoneFlowTest
    {
    protected:
        void CrossTheBoundary()
        {
            // 보는 사람
            ASSERT_NO_FATAL_FAILURE(Enter(1, 110.0f, 50.0f));
            // 떠나는 사람
            ASSERT_NO_FATAL_FAILURE(Enter(5, 101.0f, 50.0f));
            ASSERT_NO_FATAL_FAILURE(Tick());
            ASSERT_TRUE(HasSeenAppear(1, 5));
            const auto leaver = Find(5);
            ASSERT_NE(leaver, nullptr) << "떠날 사람이 입장했다";
            leaver->Get<MoveComponent>().WLock()->RequestMove(96.0f, 50.0f);
            ASSERT_NO_FATAL_FAILURE(Tick());
            ASSERT_EQ(_zone->TakeCrossings().size(), 1u) << "틱이 존 이동을 신고했다";
            _timelineEvents.clear();
        }
    };

    TEST_F(ZoneFlowLeaveReasonTest, HandoffReasonKeepsTheLeaverAsAGhostForWatchers)
    {
        ASSERT_NO_FATAL_FAILURE(CrossTheBoundary());
        ASSERT_NO_FATAL_FAILURE(Leave(5, Common::ELeaveReason::Handoff));
        ASSERT_NO_FATAL_FAILURE(Tick());

        EXPECT_FALSE(HasSeenDisappear(1, 5)) << "존 이동으로 떠난 사람은 사라지지 않는다";
        EXPECT_TRUE(_zone->IsGhost(UnitId{5})) << "고스트로 바꿔 끼운다";
        EXPECT_EQ(IdsFor(5), (std::vector{PacketId::Z2WLeaveZoneDone}));
    }

    TEST_F(ZoneFlowLeaveReasonTest, DisconnectReasonMakesTheLeaverDisappear)
    {
        ASSERT_NO_FATAL_FAILURE(CrossTheBoundary());
        ASSERT_NO_FATAL_FAILURE(Leave(5, Common::ELeaveReason::Disconnect));
        ASSERT_NO_FATAL_FAILURE(Tick());

        EXPECT_TRUE(HasSeenDisappear(1, 5)) << "접속 종료면 경계 너머 좌표여도 사라진다";
        EXPECT_FALSE(_zone->IsGhost(UnitId{5}));
    }

    // ── 6. 입장 순서와 되돌아온 경우의 스냅샷 ──────────────────────────────────

    // ── 이동 검증: 거절이면 서버 위치는 그대로, 보정은 그 사람에게만 ────────────────────────────

    // World 링크가 없으면 존 이동 요청을 보내지 못하고 표시만 푼다(경계에 갇히지 않게). 그때는 본인 HP·MP 도 같은 링크라 보낼 수 없다.
    // 링크가 돌아온 뒤 다음 경계 넘기가 존 이동 요청을 보내고, 새 존 입장이 지금 HP·MP 를 보낸다.
    TEST_F(ZoneFlowTest, CrossingWithoutAWorldLinkReleasesTheMarkAndTheNextCrossingAfterTheLinkReturnsIsSent)
    {
        TickProcessor tick(_zone);
        tick.RegistHandler();
        const auto runTick = [&] {
            Core::Message message{};
            message.msgType = static_cast<uint32_t>(EZoneMsg::ZoneTick);
            message.body = std::make_shared<ZoneTickBody>(ZoneTickBody{.deltaSeconds = 0.05f});
            ASSERT_NO_FATAL_FAILURE(tick.OnMessage(message));
            ASSERT_NO_FATAL_FAILURE(Drain());
        };
        ASSERT_NO_FATAL_FAILURE(Enter(1, 100.5f, 50.0f));
        ASSERT_NO_FATAL_FAILURE(Tick());
        _timelineEvents.clear();

        _worldLink.Clear();
        // BROADCAST 레인이 없는 받침이라 비우기 요청이 경고를 남긴다
        StdoutCapture capture;
        ASSERT_NO_FATAL_FAILURE(FromWorld(1, Common::C2ZMove{.move = Common::Position{99.5f, 50.0f}}));
        ASSERT_NO_FATAL_FAILURE(runTick());
        EXPECT_FALSE(Find(1)->IsCrossingZone()) << "표시를 풀어 다시 시도할 수 있게";
        EXPECT_TRUE(_timelineEvents.empty()) << "링크가 없으면 존 이동 요청도 본인 HP·MP 도 나가지 않는다";

        _worldLink.Set(_worldSession);
        ASSERT_NO_FATAL_FAILURE(FromWorld(1, Common::C2ZMove{.move = Common::Position{99.5f, 50.0f}}));
        ASSERT_NO_FATAL_FAILURE(runTick());
        (void)capture.Take();
        EXPECT_TRUE(Find(1)->IsCrossingZone());
        EXPECT_EQ(EventsFor(1, PacketId::Z2WZoneTransfer).size(), 1u) << "링크가 돌아온 뒤 다음 경계 넘기는 존 이동 요청을 보낸다";
    }

    // 존 2(x 100~200, y 0~100)의 오른쪽 변(x 200)은 월드 끝이다. 그 너머로의 작은 걸음은 존 이동(되돌림 왕복)이 되지 않는다.
    TEST_F(ZoneFlowTest, MoveOutsideTheWorldIsRejectedWithoutAZoneTransfer)
    {
        auto limits = _zone->GetLimits();
        // 받침의 존 표: 존 1 하나(0~200)
        limits.world = WorldBoundsOf(GetGameData().GetAll<ZoneDef>());
        ASSERT_FLOAT_EQ(limits.world.xMax, 200.0f);
        _zone->SetLimits(limits);

        ASSERT_NO_FATAL_FAILURE(Enter(1, 199.5f, 50.0f));
        ASSERT_NO_FATAL_FAILURE(Enter(2, 100.5f, 50.0f));
        ASSERT_NO_FATAL_FAILURE(Tick());
        _timelineEvents.clear();

        for (int32_t i = 0; i < 3; ++i)
        {
            // 거리 1
            ASSERT_NO_FATAL_FAILURE(FromWorld(1, Common::C2ZMove{.move = Common::Position{200.5f, 50.0f}}));
            ASSERT_NO_FATAL_FAILURE(Tick());
            EXPECT_TRUE(_zone->TakeCrossings().empty()) << "월드 밖은 존 이동이 아니다(받으면 World 가 되돌리는 왕복이 걸음마다 난다)";
        }
        EXPECT_FLOAT_EQ(Find(1)->GetPosition().x, 199.5f);
        const auto corrections = EventsFor(1, PacketId::Z2CMoveCorrect);
        ASSERT_EQ(corrections.size(), 1u) << "같은 사건(기다림 안)은 보정 한 번";
        EXPECT_EQ(corrections[0].As<Common::Z2CMoveCorrect>().reason, Common::EMoveReject::OutOfWorld);
        EXPECT_FLOAT_EQ(corrections[0].As<Common::Z2CMoveCorrect>().position.x, 199.5f);

        // 존 경계(x 100)를 넘는 것은 월드 안이라 그대로 존 이동이다.
        ASSERT_NO_FATAL_FAILURE(FromWorld(2, Common::C2ZMove{.move = Common::Position{99.5f, 50.0f}}));
        ASSERT_NO_FATAL_FAILURE(Tick());
        EXPECT_EQ(_zone->TakeCrossings().size(), 1u);
        EXPECT_TRUE(EventsFor(2, PacketId::Z2CMoveCorrect).empty());
    }

    // 존 이동이 막혀 되돌아온 사람의 스냅샷은 패킷(World 캐시 사본)이 아니라 살아 있는 Player 의 값이다(World 에 아직 안 닿은 변경 포함).
    TEST_F(ZoneFlowTest, ReturnedPlayerSnapshotCarriesTheLivePlayerValues)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 120.0f, 50.0f));
        ASSERT_NO_FATAL_FAILURE(Enter(2, 130.0f, 50.0f, 3));
        ASSERT_NO_FATAL_FAILURE(Tick());

        const auto returning = Find(2);
        ASSERT_TRUE(returning);
        RecordingUnitOfWork pickup;
        ASSERT_EQ(returning->Get<CurrencyModel>().AddCurrency(ECurrencyType::Gold, 4, pickup), EErrorCode::Success);
        ASSERT_TRUE(returning->TryBeginZoneCrossing()) << "경계를 넘어 존 이동을 요청한 상태";
        _timelineEvents.clear();

        // World 가 되돌려 보냈다(패킷의 골드 3 은 World 캐시 사본)
        ASSERT_NO_FATAL_FAILURE(Enter(2, 130.0f, 50.0f, 3));

        EXPECT_EQ(Find(2), returning) << "같은 Player 를 그대로 쓴다";
        EXPECT_FALSE(returning->IsCrossingZone()) << "이동 잠금이 풀린다";
        const auto ids = IdsFor(2);
        ASSERT_GE(ids.size(), 3u);
        EXPECT_EQ(ids[0], PacketId::Z2CEnterZoneNotify);
        EXPECT_EQ(ids[1], PacketId::Z2CPlayerSnapshot);
        EXPECT_EQ(ids[2], PacketId::Z2CUnitAppear) << "전체 시야가 스냅샷 뒤에 바로 내놓인다(제품에서는 Broadcast 레인을 거쳐 더 늦게 나간다)";
        EXPECT_TRUE(HasSeenAppear(2, 1));
        EXPECT_EQ(GoldOf(EventsFor(2, PacketId::Z2CPlayerSnapshot).front().As<Common::Z2CPlayerSnapshot>()), 7)
            << "되돌아온 사람의 스냅샷은 살아 있는 값(3 + 4)이다";
    }

    // 재화 덧셈이 int64 를 넘으면 더하기 전에 거절한다(넘친 합에 기대지 않는다).
    TEST_F(ZoneFlowTest, AddCurrencyOverflowIsRefusedBeforeAdding)
    {
        constexpr int64_t kNearMax = std::numeric_limits<int64_t>::max() - 5;
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f, kNearMax));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);

        EErrorCode result{};
        {
            ZoneUnitOfWork unitOfWork(Common::C2ZPickup{}, player.get());
            result = player->Get<CurrencyModel>().AddCurrency(ECurrencyType::Gold, 10, unitOfWork);
            if (result != EErrorCode::Success)
            {
                unitOfWork.SetError(result);
            }
        }

        EXPECT_EQ(result, EErrorCode::CurrencyOverflow);
        EXPECT_EQ(player->Get<CurrencyModel>().Get(ECurrencyType::Gold), kNearMax);
    }
}
