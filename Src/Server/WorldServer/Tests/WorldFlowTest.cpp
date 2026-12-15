#include "WorldFlowHarness.h"

// 두 단계 퇴장·존 이동·빠른 재접속·존 링크 해제가 서로 엇갈리는 순서. 받침은 WorldFlowHarness.h.
// DB 는 가짜라 "DB 에 남는다"는 DB 레인에 나간 요청(트랜잭션 하나 = 요청 하나)으로 본다.
namespace
{
    using namespace WorldFlow;

    constexpr Core::SessionId kClient = 11;
    constexpr Core::SessionId kReconnect = 12;
    constexpr PlayerId kPlayer{4'100'000'000'000'000'001};
    constexpr Common::ItemId kFur{7001};

    [[nodiscard]] Common::Z2WUnitOfWorkStream LastPickup()
    {
        return Common::Z2WUnitOfWorkStream{
            .requestId = 1,
            .tasks = {GoldRecord(6, 0), ItemAddRecord(Common::ItemInfo{kFur, Common::ItemTemplateId{2}, 1})},
        };
    }

    void ExpectPickupWrittenOnce(const std::vector<DbRequest>& requests)
    {
        const auto writes = requests
            | std::views::filter([](const auto& request) { return request.HasProcedure("dbo.usp_items_upsert"); })
            | std::ranges::to<std::vector>();
        ASSERT_EQ(writes.size(), 1u) << "줍기 결과는 DB 에 정확히 한 번 나간다";
        EXPECT_TRUE(writes[0].HasProcedure("dbo.usp_currencies_upsert")) << "골드와 아이템이 한 트랜잭션";
        EXPECT_TRUE(writes[0].shouldUseTransaction);
        EXPECT_EQ(writes[0].ownerId, kPlayer.Value()) << "DB 레인의 주인은 playerId(재접속 적재와 같은 줄)";
    }

    [[nodiscard]] std::vector<Common::ELeaveReason> LeaveReasons(const std::vector<ZoneStreamFrame>& frames)
    {
        return Only(frames, PacketId::W2ZLeaveZone)
            | std::views::transform([](const auto& frame) { return frame.template As<Common::W2ZLeaveZone>().reason; })
            | std::ranges::to<std::vector>();
    }

    // ── 받침 자체 ────────────────────────────────────────────────────────────────

    TEST_F(WorldFlowTest, HarnessLoginGoesThroughTheFakeDbIntoZoneOne)
    {
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kClient, kPlayer, "flow_login", 5));

        const auto requests = DbRequests();
        ASSERT_EQ(requests.size(), 2u);
        EXPECT_TRUE(requests[0].HasProcedure("dbo.usp_players_select"));
        EXPECT_EQ(requests[0].ownerId, static_cast<int64_t>(kClient)) << "이름 조회는 접속(세션) 레인";
        EXPECT_TRUE(requests[1].HasProcedure("dbo.usp_players_load"));
        EXPECT_EQ(requests[1].ownerId, kPlayer.Value()) << "콘텐츠 적재는 playerId 레인";

        const auto results = LoginResults(TakeGateway(), kClient);
        ASSERT_EQ(results.size(), 1u);
        EXPECT_EQ(results[0].errorCode, EErrorCode::Success);

        const auto enters = Only(TakeZoneStream(_zone1), PacketId::W2ZEnterZone);
        ASSERT_EQ(enters.size(), 1u);
        EXPECT_EQ(enters[0].playerId, kPlayer.Value());
        EXPECT_EQ(enters[0].clientSessionId, kClient);
        EXPECT_EQ(GoldIn(enters[0].As<Common::W2ZEnterZone>()), 5) << "적재한 캐시가 입장 패킷에 실린다";
        EXPECT_TRUE(TakeZoneStream(_zone2).empty());
        EXPECT_EQ(Population(ZoneId{1}), 1);
    }

    // ── 1. 마지막 줍기 직후 접속 종료 ──────────────────────────────────────────

    TEST_F(WorldFlowTest, LastPickupBeforeDisconnectIsWrittenOnceAndLeaveCompletes)
    {
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kClient, kPlayer, "flow_pickup_a"));
        (void)TakeZoneStream(_zone1);

        ZoneSendsFor(_zone1, kPlayer, kClient, LastPickup());
        ClientDisconnects(kClient);
        ASSERT_NO_FATAL_FAILURE(Pump());

        const auto player = Player(kClient);
        ASSERT_NE(player, nullptr) << "퇴장 완료 전에는 캐시가 남는다";
        EXPECT_TRUE(player->IsLeaving());
        EXPECT_EQ(CachedGold(*player), 6);
        EXPECT_NE(player->itemCache.Find(kFur), nullptr);
        EXPECT_EQ(LeaveReasons(TakeZoneStream(_zone1)), (std::vector{Common::ELeaveReason::Disconnect}));

        ZoneSendsFor(_zone1, kPlayer, kClient, Common::Z2WLeaveZoneDone{.zoneId = ZoneId{1}});
        ASSERT_NO_FATAL_FAILURE(Pump());

        EXPECT_EQ(Player(kClient), nullptr) << "퇴장 완료에 캐시를 지운다";
        EXPECT_EQ(_playerManager->Get(kPlayer), nullptr);
        EXPECT_EQ(Population(ZoneId{1}), 0);
        ExpectPickupWrittenOnce(DbRequests());
    }

    // 두 링크 사이 순서가 뒤집힘: 캐시를 남겨 두었다가 늦게 온 UoW 를 반영한다.
    TEST_F(WorldFlowTest, LastPickupArrivingAfterDisconnectIsStillWrittenOnce)
    {
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kClient, kPlayer, "flow_pickup_b"));
        (void)TakeZoneStream(_zone1);

        ClientDisconnects(kClient);
        ASSERT_NO_FATAL_FAILURE(Pump());
        EXPECT_EQ(LeaveReasons(TakeZoneStream(_zone1)), (std::vector{Common::ELeaveReason::Disconnect}));

        ZoneSendsFor(_zone1, kPlayer, kClient, LastPickup());
        ZoneSendsFor(_zone1, kPlayer, kClient, Common::Z2WLeaveZoneDone{.zoneId = ZoneId{1}});
        ASSERT_NO_FATAL_FAILURE(Pump());

        EXPECT_EQ(Player(kClient), nullptr);
        EXPECT_EQ(Population(ZoneId{1}), 0);
        ExpectPickupWrittenOnce(DbRequests());
    }

    TEST_F(WorldFlowTest, ReloginAfterLeaveLoadsBehindTheLastPickupWrite)
    {
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kClient, kPlayer, "flow_pickup_c"));
        ClientDisconnects(kClient);
        ZoneSendsFor(_zone1, kPlayer, kClient, LastPickup());
        ZoneSendsFor(_zone1, kPlayer, kClient, Common::Z2WLeaveZoneDone{.zoneId = ZoneId{1}});
        ASSERT_NO_FATAL_FAILURE(Pump());

        ClientConnects(kReconnect);
        ASSERT_NO_FATAL_FAILURE(Pump());
        ASSERT_NO_FATAL_FAILURE(LoginUntilLoad(kReconnect, kPlayer, "flow_pickup_c"));

        std::optional<size_t> write;
        std::optional<size_t> reload;
        for (const auto& [index, request] : std::views::enumerate(DbRequests()))
        {
            if (request.HasProcedure("dbo.usp_items_upsert"))
            {
                write = static_cast<size_t>(index);
            }
            if (request.HasProcedure("dbo.usp_players_load"))
            {
                // 마지막 것 = 재접속의 적재
                reload = static_cast<size_t>(index);
            }
        }
        ASSERT_TRUE(write && reload);
        EXPECT_LT(*write, *reload) << "다시 읽기가 쓰기 뒤에 줄 선다";
        EXPECT_EQ(DbRequests()[*write].ownerId, DbRequests()[*reload].ownerId) << "같은 DB 레인(playerId)";
    }

    // ── 2. 존 이동(핸드오프) 도중 접속 종료 ────────────────────────────────────

    // 존 1 의 퇴장 완료는 존 이동의 것이라 무시하고, 존 2 의 퇴장 완료에 지운다.
    TEST_F(WorldFlowTest, DisconnectAfterHandoffLeavesFromTheTargetZone)
    {
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kClient, kPlayer, "flow_handoff_a"));
        (void)TakeZoneStream(_zone1);

        ZoneSendsFor(_zone1, kPlayer, kClient, Common::Z2WZoneTransfer{.zoneId = ZoneId{1}, .x = 101.0f, .y = 50.0f});
        ClientDisconnects(kClient);
        ASSERT_NO_FATAL_FAILURE(Pump());

        EXPECT_EQ(LeaveReasons(TakeZoneStream(_zone1)), (std::vector{Common::ELeaveReason::Handoff}));
        const auto targetFrames = TakeZoneStream(_zone2);
        ASSERT_EQ(targetFrames.size(), 2u);
        EXPECT_EQ(targetFrames[0].innerPacketId, PacketId::W2ZEnterZone) << "대상 존에 입장이 먼저";
        EXPECT_EQ(LeaveReasons(targetFrames), (std::vector{Common::ELeaveReason::Disconnect})) << "그 뒤 퇴장(접속 종료)";
        EXPECT_EQ(Population(ZoneId{1}), 0);
        EXPECT_EQ(Population(ZoneId{2}), 1);

        ZoneSendsFor(_zone1, kPlayer, kClient, Common::Z2WLeaveZoneDone{.zoneId = ZoneId{1}});
        ASSERT_NO_FATAL_FAILURE(Pump());
        ASSERT_NE(Player(kClient), nullptr) << "떠난 존(존 1)의 퇴장 완료로는 지우지 않는다";

        ZoneSendsFor(_zone2, kPlayer, kClient, Common::Z2WLeaveZoneDone{.zoneId = ZoneId{2}});
        ASSERT_NO_FATAL_FAILURE(Pump());
        EXPECT_EQ(Player(kClient), nullptr);
        EXPECT_EQ(Population(ZoneId{2}), 0);
    }

    TEST_F(WorldFlowTest, PickupSentBeforeHandoffIsCarriedIntoTheTargetZone)
    {
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kClient, kPlayer, "flow_handoff_c"));
        (void)TakeZoneStream(_zone1);

        ZoneSendsFor(_zone1, kPlayer, kClient, LastPickup());
        ZoneSendsFor(_zone1, kPlayer, kClient, Common::Z2WZoneTransfer{.zoneId = ZoneId{1}, .x = 101.0f, .y = 50.0f});
        ClientDisconnects(kClient);
        ASSERT_NO_FATAL_FAILURE(Pump());

        const auto enters = Only(TakeZoneStream(_zone2), PacketId::W2ZEnterZone);
        ASSERT_EQ(enters.size(), 1u);
        const auto enter = enters[0].As<Common::W2ZEnterZone>();
        EXPECT_EQ(GoldIn(enter), 6);
        EXPECT_TRUE(std::ranges::any_of(enter.items, [](const auto& item) { return item.itemId == kFur; }));

        ZoneSendsFor(_zone2, kPlayer, kClient, Common::Z2WLeaveZoneDone{.zoneId = ZoneId{2}});
        ASSERT_NO_FATAL_FAILURE(Pump());
        EXPECT_EQ(Player(kClient), nullptr);
        ExpectPickupWrittenOnce(DbRequests());
    }

    // ── 3. 퇴장 완료 전 빠른 재접속 ────────────────────────────────────────────

    // 가짜 DB 라 "적재 결과에 줍기가 들어 있다"는 직접 못 본다: 요청 순서(쓰기 < 적재, 같은 레인)를 보고,
    // 실제 DB 가 그 순서대로 실행했을 값(6)을 적재 결과로 준다.
    TEST_F(WorldFlowTest, ReconnectWhileLeavingIsRefusedUntilTheOldLeaveCompletes)
    {
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kClient, kPlayer, "flow_reconnect_a"));
        (void)TakeZoneStream(_zone1);
        (void)TakeGateway();

        ClientDisconnects(kClient);
        ClientConnects(kReconnect);
        ASSERT_NO_FATAL_FAILURE(Pump());
        const auto requestsBefore = DbRequests().size();
        ASSERT_NO_FATAL_FAILURE(LoginUntilLoad(kReconnect, kPlayer, "flow_reconnect_a"));

        const auto refusedLogins = LoginResults(TakeGateway(), kReconnect);
        ASSERT_EQ(refusedLogins.size(), 1u);
        EXPECT_EQ(refusedLogins[0].errorCode, EErrorCode::LoginPreviousSessionClosing);
        EXPECT_EQ(DbRequests().size(), requestsBefore + 1) << "이름 조회만 나가고 콘텐츠 적재는 나가지 않는다";

        ZoneSendsFor(_zone1, kPlayer, kClient, LastPickup());
        ZoneSendsFor(_zone1, kPlayer, kClient, Common::Z2WLeaveZoneDone{.zoneId = ZoneId{1}});
        ASSERT_NO_FATAL_FAILURE(Pump());
        ASSERT_EQ(Player(kClient), nullptr);

        ASSERT_NO_FATAL_FAILURE(LoginUntilLoad(kReconnect, kPlayer, "flow_reconnect_a"));
        size_t load = 0;
        ASSERT_NO_FATAL_FAILURE(LastDbRequestCalling("dbo.usp_players_load", load));
        const auto requests = DbRequests();
        const auto write = std::ranges::find_if(requests, [](const auto& request)
        {
            return request.HasProcedure("dbo.usp_items_upsert");
        });
        ASSERT_NE(write, requests.end()) << "옛 접속의 마지막 줍기가 DB 에 나갔다";
        EXPECT_LT(static_cast<size_t>(write - requests.begin()), load) << "적재가 줍기 쓰기 뒤에 줄 선다";
        EXPECT_EQ(write->ownerId, requests[load].ownerId) << "같은 DB 레인(playerId)";
        // 실제 DB 는 쓰기 뒤에 읽으니 6 이다
        ASSERT_NO_FATAL_FAILURE(CompleteDb(load, LoadResult(6)));

        const auto player = _playerManager->Get(kPlayer);
        ASSERT_NE(player, nullptr);
        EXPECT_EQ(player->clientSessionId, kReconnect);
        EXPECT_EQ(CachedGold(*player), 6) << "적재 결과가 새 접속의 캐시에 들어간다";
        const auto enters = Only(TakeZoneStream(_zone1), PacketId::W2ZEnterZone);
        ASSERT_EQ(enters.size(), 1u);
        EXPECT_EQ(enters[0].clientSessionId, kReconnect);
        EXPECT_EQ(GoldIn(enters[0].As<Common::W2ZEnterZone>()), 6) << "적재 결과가 입장 패킷에 실린다";

        ZoneSendsFor(_zone1, kPlayer, kClient, Common::Z2WLeaveZoneDone{.zoneId = ZoneId{1}});
        ZoneSendsFor(_zone1, kPlayer, kClient, Common::Z2WZoneTransfer{.zoneId = ZoneId{1}, .x = 101.0f, .y = 50.0f});
        ASSERT_NO_FATAL_FAILURE(Pump());
        EXPECT_EQ(_playerManager->Get(kPlayer), player);
        EXPECT_FALSE(player->IsLeaving());
        EXPECT_EQ(player->GetZoneId(), ZoneId{1});
        EXPECT_TRUE(TakeZoneStream(_zone2).empty());
    }

    // ── 4. 퇴장 이유가 World -> Zone 으로 빠지지 않는다 ─────────────────────────

    // ── 5. 퇴장 완료 전 존 링크 해제 ───────────────────────────────────────────

}
