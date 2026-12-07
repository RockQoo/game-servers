#include "WorldFlowHarness.h"

// World 흐름: 두 단계 퇴장·존 이동(핸드오프)·빠른 재접속·존 링크 해제가 서로 엇갈리는 순서(리뷰 R11, C2-01).
// 받침은 WorldFlowHarness.h. 존·Gateway 가 보내는 것은 바이트로 넣고, World 가 보낸 것은 소켓 없는 세션에서 꺼낸다.
// DB 는 가짜라 SP 를 실행하지 않는다 -- "DB 에 남는다"는 DB 레인에 나간 요청(트랜잭션 하나 = 요청 하나)으로 본다.
namespace
{
    using namespace WorldFlow;

    constexpr Core::SessionId kClient = 11;
    constexpr Core::SessionId kReconnect = 12;
    constexpr PlayerId kPlayer{4'100'000'000'000'000'001};
    constexpr Common::ItemId kFur{7001};

    // 마지막 줍기(골드 6 + 털 한 묶음)를 존이 World 에 올린 UoW.
    [[nodiscard]] Common::Z2WUnitOfWorkStream LastPickup()
    {
        return Common::Z2WUnitOfWorkStream{
            .requestId = 1,
            .tasks = {GoldRecord(6, 0), ItemAddRecord(Common::ItemInfo{kFur, EItemType::Fur, 1})},
        };
    }

    // 줍기 결과를 쓰는 DB 요청 수와, 그것이 하나의 트랜잭션인지.
    void ExpectPickupWrittenOnce(const std::vector<DbRequest>& requests)
    {
        const auto writes = requests | std::views::filter([](const auto& request) { return request.Calls("dbo.usp_items_upsert"); })
            | std::ranges::to<std::vector>();
        ASSERT_EQ(writes.size(), 1u) << "줍기 결과는 DB 에 정확히 한 번 나간다";
        EXPECT_TRUE(writes[0].Calls("dbo.usp_currencies_upsert")) << "골드와 아이템이 한 트랜잭션";
        EXPECT_TRUE(writes[0].useTransaction);
        EXPECT_EQ(writes[0].ownerId, kPlayer.Value()) << "DB 레인의 주인은 playerId(재접속 적재와 같은 줄)";
    }

    // W2ZLeaveZone 들의 이유.
    [[nodiscard]] std::vector<Common::ELeaveReason> LeaveReasons(const std::vector<ZoneStreamFrame>& frames)
    {
        return Only(frames, PacketId::W2ZLeaveZone)
            | std::views::transform([](const auto& frame) { return frame.template As<Common::W2ZLeaveZone>().reason; })
            | std::ranges::to<std::vector>();
    }

    // ── 받침 자체 ────────────────────────────────────────────────────────────────

    // 로그인 한 번이 가짜 DB 두 요청(이름 조회 -> 콘텐츠 적재)을 거쳐 존 1 입장 패킷으로 나간다.
    TEST_F(WorldFlowTest, HarnessLoginGoesThroughTheFakeDbIntoZoneOne)
    {
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kClient, kPlayer, "flow_login", 5));

        const auto requests = DbRequests();
        ASSERT_EQ(requests.size(), 2u);
        EXPECT_TRUE(requests[0].Calls("dbo.usp_players_select"));
        EXPECT_EQ(requests[0].ownerId, static_cast<int64_t>(kClient)) << "이름 조회는 접속(세션) 레인";
        EXPECT_TRUE(requests[1].Calls("dbo.usp_players_load"));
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

    // 줍기 UoW 가 접속 종료보다 먼저 도착: 반영 -> 퇴장 지시 -> 퇴장 완료에 지운다.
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

    // 접속 종료가 줍기 UoW 보다 먼저 도착(두 링크 사이 순서가 뒤집힘): 캐시를 남겨 두었다가 늦게 온 UoW 를 반영한다.
    TEST_F(WorldFlowTest, LastPickupArrivingAfterDisconnectIsStillWrittenOnce)
    {
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kClient, kPlayer, "flow_pickup_b"));
        (void)TakeZoneStream(_zone1);

        ClientDisconnects(kClient);
        ASSERT_NO_FATAL_FAILURE(Pump());
        EXPECT_EQ(LeaveReasons(TakeZoneStream(_zone1)), (std::vector{Common::ELeaveReason::Disconnect}));

        // 존은 퇴장 지시를 받기 전에 줍기를 끝내 UoW 를 먼저 보냈고, 그 뒤에 퇴장 완료를 보낸다(같은 링크).
        ZoneSendsFor(_zone1, kPlayer, kClient, LastPickup());
        ZoneSendsFor(_zone1, kPlayer, kClient, Common::Z2WLeaveZoneDone{.zoneId = ZoneId{1}});
        ASSERT_NO_FATAL_FAILURE(Pump());

        EXPECT_EQ(Player(kClient), nullptr);
        EXPECT_EQ(Population(ZoneId{1}), 0);
        ExpectPickupWrittenOnce(DbRequests());
    }

    // 퇴장이 끝난 뒤 다시 로그인하면 콘텐츠 적재가 줍기 쓰기 뒤에(같은 playerId DB 레인, 나중 순서) 나간다.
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

        // 요청 번호 = DB 레인에 들어간 순서(레인 하나).
        std::optional<size_t> write;
        std::optional<size_t> reload;
        for (const auto& [index, request] : std::views::enumerate(DbRequests()))
        {
            if (request.Calls("dbo.usp_items_upsert"))
            {
                write = static_cast<size_t>(index);
            }
            if (request.Calls("dbo.usp_players_load"))
            {
                reload = static_cast<size_t>(index);   // 마지막 것 = 재접속의 적재
            }
        }
        ASSERT_TRUE(write && reload);
        EXPECT_LT(*write, *reload) << "다시 읽기가 쓰기 뒤에 줄 선다";
        EXPECT_EQ(DbRequests()[*write].ownerId, DbRequests()[*reload].ownerId) << "같은 DB 레인(playerId)";
    }

    // ── 2. 존 이동(핸드오프) 도중 접속 종료 ────────────────────────────────────

    // 이동 요청이 먼저: 존 1 에 퇴장(존 이동), 존 2 에 입장 -> 접속 종료는 존 2 로 퇴장(접속 종료).
    // 존 1 의 퇴장 완료는 존 이동의 것이라 무시하고, 존 2 의 퇴장 완료에 지운다.
    TEST_F(WorldFlowTest, DisconnectAfterHandoffLeavesFromTheTargetZone)
    {
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kClient, kPlayer, "flow_handoff_a"));
        (void)TakeZoneStream(_zone1);

        ZoneSendsFor(_zone1, kPlayer, kClient, Common::Z2WZoneTransfer{.zoneId = ZoneId{1}, .x = 101.0f, .y = 50.0f});
        ClientDisconnects(kClient);
        ASSERT_NO_FATAL_FAILURE(Pump());

        EXPECT_EQ(LeaveReasons(TakeZoneStream(_zone1)), (std::vector{Common::ELeaveReason::Handoff}));
        const auto toTarget = TakeZoneStream(_zone2);
        ASSERT_EQ(toTarget.size(), 2u);
        EXPECT_EQ(toTarget[0].innerPacketId, PacketId::W2ZEnterZone) << "대상 존에 입장이 먼저";
        EXPECT_EQ(LeaveReasons(toTarget), (std::vector{Common::ELeaveReason::Disconnect})) << "그 뒤 퇴장(접속 종료)";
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

    // 접속 종료가 먼저: 늦게 온 이동 요청은 버리고(대상 존에 유령을 만들지 않는다) 존 1 의 퇴장 완료에 지운다.
    TEST_F(WorldFlowTest, HandoffArrivingAfterDisconnectIsDropped)
    {
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kClient, kPlayer, "flow_handoff_b"));
        (void)TakeZoneStream(_zone1);

        ClientDisconnects(kClient);
        ZoneSendsFor(_zone1, kPlayer, kClient, Common::Z2WZoneTransfer{.zoneId = ZoneId{1}, .x = 101.0f, .y = 50.0f});
        ASSERT_NO_FATAL_FAILURE(Pump());

        EXPECT_EQ(LeaveReasons(TakeZoneStream(_zone1)), (std::vector{Common::ELeaveReason::Disconnect}));
        EXPECT_TRUE(TakeZoneStream(_zone2).empty()) << "대상 존에는 아무것도 가지 않는다";
        EXPECT_EQ(Population(ZoneId{2}), 0);

        ZoneSendsFor(_zone1, kPlayer, kClient, Common::Z2WLeaveZoneDone{.zoneId = ZoneId{1}});
        ASSERT_NO_FATAL_FAILURE(Pump());
        EXPECT_EQ(Player(kClient), nullptr);
        EXPECT_EQ(Population(ZoneId{1}), 0);
    }

    // 이동 직전에 존 1 이 올린 줍기 UoW 는 이동 스냅샷(존 2 입장)에 실린다 -- 같은 링크로 이동 요청보다 먼저 왔다.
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

    // 옛 접속이 퇴장 중일 때 같은 계정 로그인은 콘텐츠를 읽기 전에 거절된다. 퇴장 완료 뒤 다시 하면 콘텐츠 적재가
    // 옛 접속의 마지막 줍기 쓰기 뒤에(같은 playerId DB 레인, 나중 요청 번호) 나가고, 그 적재 결과가 입장 패킷까지 간다.
    // 옛 접속의 늦은 메시지는 새 접속을 건드리지 않는다.
    // 가짜 DB 는 SP 를 실행하지 않으므로 "적재 결과에 줍기가 들어 있다"는 직접 볼 수 없다 -- 요청 순서(쓰기 < 적재, 같은 레인)를
    // 보고, 실제 DB 가 그 순서대로 실행했을 값(6)을 적재 결과로 주어 캐시·입장 패킷이 그 값을 싣는지 본다.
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

        const auto refused = LoginResults(TakeGateway(), kReconnect);
        ASSERT_EQ(refused.size(), 1u);
        EXPECT_EQ(refused[0].errorCode, EErrorCode::LoginPreviousSessionClosing);
        EXPECT_EQ(DbRequests().size(), requestsBefore + 1) << "이름 조회만 나가고 콘텐츠 적재는 나가지 않는다";

        // 옛 접속의 마지막 줍기와 퇴장 완료.
        ZoneSendsFor(_zone1, kPlayer, kClient, LastPickup());
        ZoneSendsFor(_zone1, kPlayer, kClient, Common::Z2WLeaveZoneDone{.zoneId = ZoneId{1}});
        ASSERT_NO_FATAL_FAILURE(Pump());
        ASSERT_EQ(Player(kClient), nullptr);

        ASSERT_NO_FATAL_FAILURE(LoginUntilLoad(kReconnect, kPlayer, "flow_reconnect_a"));
        size_t load = 0;
        ASSERT_NO_FATAL_FAILURE(LastDbRequestCalling("dbo.usp_players_load", load));
        const auto requests = DbRequests();
        const auto write = std::ranges::find_if(requests, [](const auto& request) { return request.Calls("dbo.usp_items_upsert"); });
        ASSERT_NE(write, requests.end()) << "옛 접속의 마지막 줍기가 DB 에 나갔다";
        EXPECT_LT(static_cast<size_t>(write - requests.begin()), load) << "적재가 줍기 쓰기 뒤에 줄 선다";
        EXPECT_EQ(write->ownerId, requests[load].ownerId) << "같은 DB 레인(playerId)";
        ASSERT_NO_FATAL_FAILURE(CompleteDb(load, LoadResult(6)));   // 실제 DB 는 쓰기 뒤에 읽으니 6 이다

        const auto player = _playerManager->Get(kPlayer);
        ASSERT_NE(player, nullptr);
        EXPECT_EQ(player->clientSessionId, kReconnect);
        EXPECT_EQ(CachedGold(*player), 6) << "적재 결과가 새 접속의 캐시에 들어간다";
        const auto enters = Only(TakeZoneStream(_zone1), PacketId::W2ZEnterZone);
        ASSERT_EQ(enters.size(), 1u);
        EXPECT_EQ(enters[0].clientSessionId, kReconnect);
        EXPECT_EQ(GoldIn(enters[0].As<Common::W2ZEnterZone>()), 6) << "적재 결과가 입장 패킷에 실린다";

        // 옛 접속의 늦은 메시지(퇴장 완료가 한 번 더, 이동 요청)는 새 접속을 지우거나 옮기지 않는다.
        ZoneSendsFor(_zone1, kPlayer, kClient, Common::Z2WLeaveZoneDone{.zoneId = ZoneId{1}});
        ZoneSendsFor(_zone1, kPlayer, kClient, Common::Z2WZoneTransfer{.zoneId = ZoneId{1}, .x = 101.0f, .y = 50.0f});
        ASSERT_NO_FATAL_FAILURE(Pump());
        EXPECT_EQ(_playerManager->Get(kPlayer), player);
        EXPECT_FALSE(player->IsLeaving());
        EXPECT_EQ(player->GetZoneId(), ZoneId{1});
        EXPECT_TRUE(TakeZoneStream(_zone2).empty());
    }

    // 재접속의 이름 조회가 끝나 콘텐츠 적재가 DB 에 줄 선 뒤에야 옛 접속의 끊김이 알려진 경우(서버가 옛 TCP 끊김을 늦게 안다).
    // 옛 접속의 마지막 줍기는 적재 요청 뒤에 DB 에 쓰이므로 적재 결과에 없다.
    //
    // 기대: 옛 상태(줍기 전)가 새 접속을 덮지 않는다 -- 새 접속이 존에 들고 들어가는 값과 World 캐시가 마지막 줍기를 포함하거나,
    //       아니면 옛 접속이 퇴장을 마칠 때까지 새 로그인이 거절된다.
    // 실제(버그): LoadPlayerContent 의 "앞선 접속이 퇴장 중인가" 검사는 적재 요청을 보내기 전에 한 번뿐이고, 적재 완료
    //       (OnPlayerLoaded)는 다시 보지 않는다. 줍기 전 값(골드 0)으로 캐시를 채우고 존 1 에 입장시킨다. 옛 접속의 줍기 UoW 는
    //       아직 색인이 옛 PlayerInfo 를 가리킬 때 와서 옛 캐시에만 반영되고 함께 지워진다. 그 뒤 새 접속이 골드 5 를 주우면
    //       (재화는 절대값 UPSERT) DB 에 5 가 쓰여 옛 접속의 마지막 줍기(6)가 사라진다(테스트 마지막 검사).
    TEST_F(WorldFlowTest, DISABLED_LateDisconnectDuringReloginLoadDoesNotLetOldStateWin)
    {
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kClient, kPlayer, "flow_reconnect_b"));
        (void)TakeZoneStream(_zone1);

        ClientConnects(kReconnect);
        ASSERT_NO_FATAL_FAILURE(Pump());
        ASSERT_NO_FATAL_FAILURE(LoginUntilLoad(kReconnect, kPlayer, "flow_reconnect_b"));
        size_t load = 0;   // 옛 접속이 아직 퇴장 중이 아니라 적재가 나간다
        ASSERT_NO_FATAL_FAILURE(LastDbRequestCalling("dbo.usp_players_load", load));

        // 이제야 옛 접속의 끊김이 온다. 존은 마지막 줍기를 올리고 퇴장을 끝낸다.
        ClientDisconnects(kClient);
        ZoneSendsFor(_zone1, kPlayer, kClient, LastPickup());
        ZoneSendsFor(_zone1, kPlayer, kClient, Common::Z2WLeaveZoneDone{.zoneId = ZoneId{1}});
        ASSERT_NO_FATAL_FAILURE(Pump());

        // 적재는 DB 레인에서 줍기 쓰기보다 먼저 줄을 섰으니 줍기 전 값이다.
        ASSERT_NO_FATAL_FAILURE(CompleteDb(load, LoadResult(0)));

        const auto results = LoginResults(TakeGateway(), kReconnect);
        ASSERT_FALSE(results.empty());
        if (results.back().errorCode != EErrorCode::Success)
        {
            SUCCEED() << "새 로그인이 거절됐다 -- 옛 상태로 들어가지 않았다";
            return;
        }
        const auto player = _playerManager->Get(kPlayer);
        ASSERT_NE(player, nullptr);
        EXPECT_EQ(CachedGold(*player), 6) << "새 접속의 World 캐시가 옛 접속의 마지막 줍기를 잃었다";
        const auto enters = Only(TakeZoneStream(_zone1), PacketId::W2ZEnterZone);
        ASSERT_FALSE(enters.empty());
        const auto enteredGold = GoldIn(enters.back().As<Common::W2ZEnterZone>());
        EXPECT_EQ(enteredGold, 6) << "새 접속이 줍기 전 값으로 존에 들어갔다";

        // 새 접속이 골드 5 를 더 줍는다. 존은 자기가 받은 값(enteredGold)에서 시작한다.
        ZoneSendsFor(_zone1, kPlayer, kReconnect,
                     Common::Z2WUnitOfWorkStream{.requestId = 2, .tasks = {GoldRecord(enteredGold + 5, enteredGold)}});
        ASSERT_NO_FATAL_FAILURE(Pump());
        const auto requests = DbRequests();
        const auto lastGoldWrite = std::ranges::find_if(requests | std::views::reverse, [](const auto& request) {
            return request.Calls("dbo.usp_currencies_upsert");
        });
        ASSERT_NE(lastGoldWrite, (requests | std::views::reverse).end());
        EXPECT_EQ(std::get<int64_t>(lastGoldWrite->commands.back().params.at(2)), 11)
            << "DB 에 마지막으로 쓴 골드가 6 + 5 가 아니다 -- 옛 접속의 마지막 줍기(6)를 새 접속의 절대값 쓰기가 덮었다";
    }

    // ── 4. 퇴장 이유가 World -> Zone 으로 빠지지 않는다 ─────────────────────────

    // 접속 종료면 Disconnect, 존 이동이면 떠난 존에 Handoff. 존 쪽(이유 -> 고스트/사라짐 표시)은 ZoneTests 의 ZoneFlowTest.
    TEST_F(WorldFlowTest, LeaveReasonIsHandoffForTheSourceZoneAndDisconnectOtherwise)
    {
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kClient, kPlayer, "flow_reason"));
        (void)TakeZoneStream(_zone1);

        ZoneSendsFor(_zone1, kPlayer, kClient, Common::Z2WZoneTransfer{.zoneId = ZoneId{1}, .x = 101.0f, .y = 50.0f});
        ASSERT_NO_FATAL_FAILURE(Pump());
        const auto fromSource = Only(TakeZoneStream(_zone1), PacketId::W2ZLeaveZone);
        ASSERT_EQ(fromSource.size(), 1u);
        EXPECT_EQ(fromSource[0].As<Common::W2ZLeaveZone>().reason, Common::ELeaveReason::Handoff);
        EXPECT_EQ(fromSource[0].playerId, kPlayer.Value());
        EXPECT_EQ(fromSource[0].clientSessionId, kClient);
        // 바이트로도 본다: 이유는 본문의 첫(유일한) 바이트다. 클라이언트·존이 같은 값을 읽는다.
        ASSERT_EQ(fromSource[0].innerPayload.size(), 1u);
        EXPECT_EQ(fromSource[0].innerPayload[0], static_cast<byte>(Common::ELeaveReason::Handoff));

        // 존 2 에서 다시 존 1 로 이동하면 이번엔 존 2 가 떠난 존이다.
        (void)TakeZoneStream(_zone2);
        ZoneSendsFor(_zone2, kPlayer, kClient, Common::Z2WZoneTransfer{.zoneId = ZoneId{2}, .x = 99.0f, .y = 50.0f});
        ASSERT_NO_FATAL_FAILURE(Pump());
        EXPECT_EQ(LeaveReasons(TakeZoneStream(_zone2)), (std::vector{Common::ELeaveReason::Handoff}));

        ClientDisconnects(kClient);
        ASSERT_NO_FATAL_FAILURE(Pump());
        EXPECT_EQ(LeaveReasons(TakeZoneStream(_zone1)), (std::vector{Common::ELeaveReason::Disconnect}));
    }

    // ── 5. 퇴장 완료 전 존 링크 해제 ───────────────────────────────────────────

    // 퇴장 완료를 보낼 존이 끊겼다: 그 링크로 먼저 온 UoW 를 반영한 뒤 World 가 대신 퇴장을 끝낸다.
    TEST_F(WorldFlowTest, ZoneLinkClosingBeforeLeaveDoneStillAppliesItsLastPickupAndRemoves)
    {
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kClient, kPlayer, "flow_link_a"));
        ClientDisconnects(kClient);
        ASSERT_NO_FATAL_FAILURE(Pump());
        ASSERT_NE(Player(kClient), nullptr);

        ZoneSendsFor(_zone1, kPlayer, kClient, LastPickup());
        ZoneLinkCloses(_zone1);
        ASSERT_NO_FATAL_FAILURE(Pump());

        EXPECT_EQ(Player(kClient), nullptr) << "응답할 존이 없으니 World 가 퇴장을 끝낸다";
        EXPECT_FALSE(_zoneRegistry->Find(ZoneKey{ZoneId{1}, Common::kFirstChannel}).has_value());
        ExpectPickupWrittenOnce(DbRequests());
    }

    // 접속 중에 존 링크가 끊겼다가 접속이 끊기면 기다릴 존이 없어 바로 지운다.
    TEST_F(WorldFlowTest, DisconnectAfterTheZoneLinkIsGoneRemovesImmediately)
    {
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kClient, kPlayer, "flow_link_b"));
        ZoneLinkCloses(_zone1);
        ASSERT_NO_FATAL_FAILURE(Pump());
        ASSERT_NE(Player(kClient), nullptr) << "접속 중인 사람은 링크가 끊겨도 남는다";

        ClientDisconnects(kClient);
        ASSERT_NO_FATAL_FAILURE(Pump());
        EXPECT_EQ(Player(kClient), nullptr);
    }

    // 존 링크가 끊기고, World 가 대신 만든 퇴장 완료가 그 사람의 레인에서 돌기 전에 같은 존이 새 연결로 다시 등록됐다.
    //
    // 기대: 끊긴 링크에 있던 사람의 퇴장이 끝난다(캐시가 지워지고 그 계정으로 다시 로그인할 수 있다).
    // 실제(버그): RemoveZoneLink 가 만든 퇴장 완료는 세션이 비어 있다(RecvStreamBody::session 이 nullptr). 처리할 때 같은
    //       존 키로 새 연결이 등록돼 있으면 HandleLeaveZoneDone 이 "지금 존의 연결에서 온 응답이 아니다"로 버린다. 새 존 프로세스는
    //       그 사람을 모르므로 퇴장 완료를 보낼 일이 없고, 캐시가 퇴장 중인 채 영영 남아 그 계정의 로그인이
    //       LoginPreviousSessionClosing 으로 계속 거절된다.
    TEST_F(WorldFlowTest, DISABLED_LeaveCompletesEvenIfTheZoneReRegistersBeforeTheSynthesizedDone)
    {
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kClient, kPlayer, "flow_link_c"));
        ClientDisconnects(kClient);
        ASSERT_NO_FATAL_FAILURE(Pump());

        // 끊김 처리(링크 레인)가 대신 만든 퇴장 완료를 그 사람의 레인 끝에 넣는다. 그 앞에 새 연결의 등록이 끼어든다.
        // 레인을 막아 둔 채 둘을 넣어 순서를 고정한다: 큐 [끊김, 등록] -> 끊김 처리가 넣는 퇴장 완료는 등록 뒤에 선다.
        // (막지 않으면 레인이 끊김을 등록보다 먼저 처리해 퇴장 완료가 등록 앞에 설 수 있다 -- 그때는 버그가 있어도 통과한다.)
        const auto restarted = _tap.Make();
        {
            const auto hold = HoldBasic();
            ZoneLinkCloses(_zone1);
            RegisterZone(restarted, ZoneId{1}, 0.0f);
        }
        ASSERT_NO_FATAL_FAILURE(Pump());
        ASSERT_TRUE(_zoneRegistry->Find(ZoneKey{ZoneId{1}, Common::kFirstChannel}).has_value()) << "새 연결이 등록됐다";

        EXPECT_EQ(Player(kClient), nullptr) << "끊긴 존에 있던 사람의 퇴장이 끝나지 않고 캐시가 남았다";

        ClientConnects(kReconnect);
        ASSERT_NO_FATAL_FAILURE(Pump());
        (void)TakeGateway();
        ASSERT_NO_FATAL_FAILURE(LoginUntilLoad(kReconnect, kPlayer, "flow_link_c"));
        for (const auto& result : LoginResults(TakeGateway(), kReconnect))
        {
            EXPECT_NE(result.errorCode, EErrorCode::LoginPreviousSessionClosing) << "그 계정이 다시 로그인하지 못한다";
        }
    }

    // 위 TC 의 반대 순서: 존 프로세스가 재시작해 새 연결의 등록이 옛 링크의 끊김 처리보다 먼저 돌았다(리뷰 C1-01).
    //
    // 기대: 끊긴 링크에 있던 사람의 퇴장이 끝난다(캐시가 지워지고 그 계정으로 다시 로그인할 수 있다).
    // 실제(버그): ZoneRegistry::Add 가 같은 키를 새 연결로 덮어써, 늦게 온 끊김의 RemoveBySession(옛 세션)은 지울 것이 없다.
    //       RemoveZoneLink 는 "그 사람의 존 키가 등록부에 없는 사람"만 퇴장 완료를 대신 만드는데, Find 가 새 등록을 찾아
    //       퇴장 완료를 아예 만들지 않는다. 새 존 프로세스는 그 사람의 W2ZLeaveZone 을 받은 적이 없어 퇴장 완료를 보낼 일이
    //       없으므로 캐시가 퇴장 중인 채 영영 남고, 그 계정의 로그인이 LoginPreviousSessionClosing 으로 계속 거절된다.
    //       위 TC 의 HandleLeaveZoneDone 만 고쳐서는 이 순서가 통과하지 않는다 -- 고칠 때 두 TC 를 같이 켠다.
    TEST_F(WorldFlowTest, DISABLED_LeaveCompletesEvenIfTheRestartedZoneRegistersBeforeTheOldLinkCloses)
    {
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kClient, kPlayer, "flow_link_d"));
        ClientDisconnects(kClient);
        ASSERT_NO_FATAL_FAILURE(Pump());
        ASSERT_TRUE(Player(kClient) && Player(kClient)->IsLeaving()) << "존 1 의 퇴장 완료를 기다리는 중이다";

        // 레인을 막아 둔 채 [새 연결 등록, 옛 링크 끊김] 순서로 넣는다(레인이 하나라 넣은 순서 = 처리 순서).
        const auto restarted = _tap.Make();
        {
            const auto hold = HoldBasic();
            RegisterZone(restarted, ZoneId{1}, 0.0f);
            ZoneLinkCloses(_zone1);
        }
        ASSERT_NO_FATAL_FAILURE(Pump());
        const auto zone1 = _zoneRegistry->Find(ZoneKey{ZoneId{1}, Common::kFirstChannel});
        ASSERT_TRUE(zone1.has_value()) << "새 연결의 등록은 옛 링크 끊김에 지워지지 않는다";
        EXPECT_EQ(zone1->zoneSession, restarted);

        EXPECT_EQ(Player(kClient), nullptr) << "끊긴 존에 있던 사람의 퇴장이 끝나지 않고 캐시가 남았다";

        ClientConnects(kReconnect);
        ASSERT_NO_FATAL_FAILURE(Pump());
        (void)TakeGateway();
        ASSERT_NO_FATAL_FAILURE(LoginUntilLoad(kReconnect, kPlayer, "flow_link_d"));
        for (const auto& result : LoginResults(TakeGateway(), kReconnect))
        {
            EXPECT_NE(result.errorCode, EErrorCode::LoginPreviousSessionClosing) << "그 계정이 다시 로그인하지 못한다";
        }
    }

    // 접속 중에 존 링크가 끊기고 같은 존이 새 연결로 다시 등록된 뒤, 옛 프로세스에 있던 사람이 접속을 끊었다(리뷰 C1-01).
    // 위 두 DISABLED TC 와 달리 끊김 처리 때 퇴장 중이 아니어서 대신 만든 퇴장 완료가 없다 -- 퇴장 완료는 새 존 연결에서만 온다.
    //
    // 기대: 새 존의 인원은 0 이다(그 사람은 새 존에 들어간 적이 없다).
    // 실제(버그): ZoneRegistry::Add 가 같은 키를 덮어쓰며 인원 카운터를 0 으로 새로 만든다. RemoveZoneLink 는 퇴장 중인 사람만
    //       정리하므로 접속 중이던 사람은 존 키(존 1)를 든 채 남는다. 접속을 끊으면 HandleClientDisconnected 가 Find(키)로 새 연결을
    //       찾아 W2ZLeaveZone 을 보내고, 새 존 프로세스는 모르는 사람에게도 퇴장 완료로 답한다(ZoneFlowTest
    //       LeaveForSomeoneNotInTheZoneIsStillAnswered). 그 응답은 지금 존의 연결에서 왔으므로 HandleLeaveZoneDone 이 받아
    //       ReleaseZone 이 새 카운터를 0 -> -1 로 줄인다. PickChannel 이 그만큼 정원을 넘겨 받고 한산한 채널 고르기도 기운다.
    //       Add 주석의 "이전 프로세스의 사람들은 그 연결이 끊길 때 퇴장 처리됐다"는 접속 중인 사람에게는 맞지 않는다.
    TEST_F(WorldFlowTest, DISABLED_RestartedZonePopulationStaysZeroWhenAnOldOccupantLeaves)
    {
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kClient, kPlayer, "flow_link_e"));
        ASSERT_EQ(Population(ZoneId{1}), 1);

        ZoneLinkCloses(_zone1);
        ASSERT_NO_FATAL_FAILURE(Pump());
        ASSERT_TRUE(Player(kClient) && !Player(kClient)->IsLeaving()) << "접속 중인 사람은 링크가 끊겨도 남는다";

        const auto restarted = _tap.Make();
        RegisterZone(restarted, ZoneId{1}, 0.0f);
        ASSERT_NO_FATAL_FAILURE(Pump());
        const auto registered = _zoneRegistry->Find(ZoneKey{ZoneId{1}, Common::kFirstChannel});
        ASSERT_TRUE(registered.has_value());
        ASSERT_EQ(registered->zoneSession, restarted);
        ASSERT_EQ(registered->Population(), 0) << "재등록은 인원을 0 부터 센다";

        ClientDisconnects(kClient);
        ASSERT_NO_FATAL_FAILURE(Pump());

        // 퇴장 지시가 어디로 가는지는 단언하지 않는다(리뷰 C1-02) -- 새 존 연결로 가는 것 자체가 버그의 한 원인이라, 링크가
        // 끊길 때 존 키를 비우는 식으로 고치면 아무것도 가지 않고 바로 지워진다. 지금처럼 퇴장 지시가 새 존 연결로 갔을 때만
        // 새 존 프로세스의 실제 답(모르는 사람에게도 퇴장 완료, ZoneFlowTest LeaveForSomeoneNotInTheZoneIsStillAnswered)을 흉내 낸다.
        if (!LeaveReasons(TakeZoneStream(restarted)).empty())
        {
            ZoneSendsFor(restarted, kPlayer, kClient, Common::Z2WLeaveZoneDone{.zoneId = ZoneId{1}});
            ASSERT_NO_FATAL_FAILURE(Pump());
        }

        EXPECT_EQ(Player(kClient), nullptr) << "접속을 끊은 사람의 캐시가 남았다";
        const auto after = _zoneRegistry->Find(ZoneKey{ZoneId{1}, Common::kFirstChannel});
        ASSERT_TRUE(after.has_value());
        EXPECT_EQ(after->Population(), 0) << "새 존에 들어간 적 없는 사람의 퇴장이 새 카운터를 줄였다";
    }

    // 접속 중에 존 링크가 끊기고 같은 존이 새 연결로 다시 등록된 뒤, 옛 프로세스에 있던 사람이 접속한 채 계속 움직인다(리뷰 C1-03).
    //
    // 기대: 새 존 프로세스는 그 사람을 모르므로, World 는 그 사람의 게임 패킷을 넘기기 전에 다시 입장시키거나(W2ZEnterZone)
    //       캐시를 정리해야 한다. 어느 존에도 없는 채 접속만 살아 있는 상태로 두면 안 된다.
    // 실제(버그): RemoveZoneLink 는 퇴장 중인 사람만 정리해, 접속 중이던 사람은 존 키(존 1)를 든 채 남는다. ZoneRegistry::Add 가
    //       같은 키로 새 연결을 받아 주면 HandleFromClient 의 Find(키)가 새 연결을 찾아 C2Z 를 그대로 넘긴다. 새 존은 입장을 받은
    //       적이 없는 사람의 패킷이라 아무 일도 하지 않고, 다시 입장시키는 곳도 없어 클라이언트는 접속된 채 멈춘다.
    //       (클라이언트를 끊는 쪽으로 고치면 Gateway 로 가는 끊기 지시를 보도록 마지막 단언을 바꾼다 -- 지금은 그런 패킷이 없다.)
    TEST_F(WorldFlowTest, DISABLED_RestartedZoneReentersAnOldOccupantBeforeForwardingTheirPackets)
    {
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kClient, kPlayer, "flow_link_f"));
        (void)TakeZoneStream(_zone1);

        ZoneLinkCloses(_zone1);
        ASSERT_NO_FATAL_FAILURE(Pump());
        ASSERT_TRUE(Player(kClient) && !Player(kClient)->IsLeaving()) << "접속 중인 사람은 링크가 끊겨도 남는다";

        const auto restarted = _tap.Make();
        RegisterZone(restarted, ZoneId{1}, 0.0f);
        ASSERT_NO_FATAL_FAILURE(Pump());
        const auto registered = _zoneRegistry->Find(ZoneKey{ZoneId{1}, Common::kFirstChannel});
        ASSERT_TRUE(registered.has_value());
        ASSERT_EQ(registered->zoneSession, restarted);

        // 이동 요청(C2ZMove). World 는 C2Z 를 해석하지 않고 넘기므로 안쪽은 id 와 위치 바이트(x, y)만 맞춘다.
        Core::ByteWriter move;
        move << 10.0f << 10.0f;
        const auto relay = Common::WrapRelay(kClient, static_cast<uint16_t>(PacketId::C2ZMove), move.TakeBuffer());
        _gatewayHandler.OnPacket(_gateway,
                                 Core::PacketHeader{.bodySize = static_cast<uint32_t>(relay.size()),
                                                    .id = static_cast<uint16_t>(PacketId::G2WRelay)},
                                 relay);
        ASSERT_NO_FATAL_FAILURE(Pump());

        // 새 존이 받은 그 사람의 패킷들(보낸 순서). 무엇이든 받았다면 첫 것은 입장이어야 한다.
        const auto toRestarted = TakeZoneStream(restarted)
            | std::views::filter([](const auto& frame) { return frame.playerId == kPlayer.Value(); })
            | std::ranges::to<std::vector>();
        const bool entered = !toRestarted.empty() && toRestarted.front().innerPacketId == PacketId::W2ZEnterZone;
        if (!toRestarted.empty())
        {
            EXPECT_TRUE(entered) << "새 존이 입장을 받은 적 없는 사람의 패킷(첫 안쪽 id "
                                 << std::to_underlying(toRestarted.front().innerPacketId) << ")을 받았다";
        }
        EXPECT_TRUE(entered || Player(kClient) == nullptr)
            << "그 사람이 다시 입장하지도, 정리되지도 않고 어느 존에도 없는 채 접속만 남았다";
    }

    // ── 6. 주인(owner) 고르기 -- BASIC 레인 여럿 ─────────────────────────────────
    // 위 TC 들은 레인이 하나라 2단 수신이 주인을 잘못 골라도(예: 사람 단위 봉투를 링크 세션 id 로 넣기) 같은 레인이라
    // 통과한다. 여기서는 BASIC 레인을 여럿 띄우고, 단계마다 Pump 로 끝낸 뒤 레인별로 들어온 메시지 수를 본다.
    // 링크(1단)·사람(2단)이 서로 다른 레인에 가도록 값을 골랐다(첫 단언). 레인이 여럿이라 단계 사이 순서는 Pump 로만 정한다.
    class WorldFlowMultiLaneTest : public WorldFlowTest
    {
    protected:
        static constexpr int32_t kLanes = 8;
        // 접속 id. 링크 세션(Gateway 1, 존 1·2 = 2·3)·kPlayer 와 다른 레인에 가는 값(첫 단언이 확인한다).
        static constexpr Core::SessionId kLaneClient = 12;
        [[nodiscard]] int32_t BasicLaneCount() const override { return kLanes; }

        // 주인마다 그 레인에 들어왔어야 할 메시지 수 -> 레인별 기대 수.
        [[nodiscard]] static std::vector<uint64_t> Expect(const std::initializer_list<std::pair<int64_t, uint64_t>> perOwner)
        {
            std::vector<uint64_t> lanes(kLanes, 0);
            for (const auto& [owner, count] : perOwner)
            {
                lanes[BasicLaneOf(owner)] += count;
            }
            return lanes;
        }

        // 쓰는 주인들이 서로 다른 레인에 가는지. 같으면 주인을 잘못 골라도 드러나지 않는다.
        void ExpectDistinctLanes(const std::initializer_list<int64_t> owners)
        {
            std::set<size_t> lanes;
            for (const auto owner : owners)
            {
                lanes.insert(BasicLaneOf(owner));
            }
            ASSERT_EQ(lanes.size(), owners.size()) << "주인 값을 바꿔 서로 다른 레인에 가게 한다";
        }

        [[nodiscard]] int64_t GatewayOwner() const { return static_cast<int64_t>(_gateway->Id()); }
        [[nodiscard]] static int64_t SessionOwner(const Core::Session::SPtr& link) { return static_cast<int64_t>(link->Id()); }
    };

    // 로그인 전 접속은 세션 id, 로그인 뒤 사람 단위(UoW·이동 요청·접속 종료·퇴장 완료)는 playerId 레인으로 간다.
    TEST_F(WorldFlowMultiLaneTest, PlayerMessagesGoToThePlayerIdLane)
    {
        const auto gateway = GatewayOwner();
        const auto zone1 = SessionOwner(_zone1);
        const auto zone2 = SessionOwner(_zone2);
        const auto client = static_cast<int64_t>(kLaneClient);
        const auto player = kPlayer.Value();
        ASSERT_NO_FATAL_FAILURE(ExpectDistinctLanes({gateway, zone1, zone2, client, player}));

        ClientConnects(kLaneClient);
        ASSERT_NO_FATAL_FAILURE(Pump());
        EXPECT_EQ(TakeBasicLaneMessages(), Expect({{gateway, 1}, {client, 1}})) << "로그인 전 접속 알림은 세션 id 주인";

        ASSERT_NO_FATAL_FAILURE(LoginUntilLoad(kLaneClient, kPlayer, "flow_owner"));
        size_t load = 0;
        ASSERT_NO_FATAL_FAILURE(LastDbRequestCalling("dbo.usp_players_load", load));
        ASSERT_NO_FATAL_FAILURE(CompleteDb(load, LoadResult()));
        ASSERT_NE(_playerManager->Get(kPlayer), nullptr);
        (void)TakeBasicLaneMessages();

        ZoneSendsFor(_zone1, kPlayer, kLaneClient, LastPickup());
        ASSERT_NO_FATAL_FAILURE(Pump());
        EXPECT_EQ(TakeBasicLaneMessages(), Expect({{zone1, 1}, {player, 1}})) << "UoW: 링크 레인 -> playerId 레인";

        ZoneSendsFor(_zone1, kPlayer, kLaneClient, Common::Z2WZoneTransfer{.zoneId = ZoneId{1}, .x = 101.0f, .y = 50.0f});
        ASSERT_NO_FATAL_FAILURE(Pump());
        EXPECT_EQ(TakeBasicLaneMessages(), Expect({{zone1, 1}, {player, 1}})) << "이동 요청: 링크 레인 -> playerId 레인";
        EXPECT_EQ(Population(ZoneId{2}), 1);

        ClientDisconnects(kLaneClient);
        ASSERT_NO_FATAL_FAILURE(Pump());
        EXPECT_EQ(TakeBasicLaneMessages(), Expect({{gateway, 1}, {player, 1}})) << "로그인 뒤 접속 종료는 playerId 주인";

        ZoneSendsFor(_zone2, kPlayer, kLaneClient, Common::Z2WLeaveZoneDone{.zoneId = ZoneId{2}});
        ASSERT_NO_FATAL_FAILURE(Pump());
        EXPECT_EQ(TakeBasicLaneMessages(), Expect({{zone2, 1}, {player, 1}})) << "퇴장 완료: 링크 레인 -> playerId 레인";
        EXPECT_EQ(Player(kLaneClient), nullptr);
        ExpectPickupWrittenOnce(DbRequests());
    }

    // 무패킷 시간 초과 후보(TIMER 가 고름)는 그 사람의 주인 레인으로 간다(리뷰 C1-01): 로그인 전이면 세션 id, 로그인 뒤면 playerId.
    // 클라이언트 패킷처럼 Gateway 단계 레인(Gateway 세션 id)을 먼저 거친다(2차 리뷰 C1-02, 아래 TC).
    // 로그인 전 연결의 ③(loginInProgress·끊기 요청)은 세션 id 레인 전용이라 다른 레인에서 다시 보면 경합이다.
    TEST_F(WorldFlowMultiLaneTest, KeepAliveCandidatesGoToTheOwnersLane)
    {
        constexpr auto kTimeout = KeepAliveSettings{}.timeout;
        const auto gateway = GatewayOwner();
        const auto client = static_cast<int64_t>(kLaneClient);
        const auto player = kPlayer.Value();
        ASSERT_NO_FATAL_FAILURE(ExpectDistinctLanes({gateway, client, player}));

        ClientConnects(kLaneClient);
        GatewaySendsFor(kLaneClient, Common::C2WPing{});
        ASSERT_NO_FATAL_FAILURE(Pump());
        (void)TakeBasicLaneMessages();
        AdvanceClock(kTimeout);
        ASSERT_NO_FATAL_FAILURE(RunKeepAliveCheck());
        EXPECT_EQ(TakeBasicLaneMessages(), Expect({{gateway, 1}, {client, 1}})) << "로그인 전 후보는 Gateway 단계 레인을 거쳐 세션 id 레인";
        EXPECT_EQ(TakeGatewayDisconnects(), std::vector<uint64_t>{kLaneClient});
        ClientDisconnects(kLaneClient);
        ASSERT_NO_FATAL_FAILURE(Pump());
        ASSERT_EQ(Player(kLaneClient), nullptr);

        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kLaneClient, kPlayer, "flow_owner_keepalive"));
        (void)TakeBasicLaneMessages();
        AdvanceClock(kTimeout);
        ASSERT_NO_FATAL_FAILURE(RunKeepAliveCheck());
        EXPECT_EQ(TakeBasicLaneMessages(), Expect({{gateway, 1}, {player, 1}})) << "로그인 뒤 후보는 Gateway 단계 레인을 거쳐 playerId 레인";
        EXPECT_EQ(TakeGatewayDisconnects(), std::vector<uint64_t>{kLaneClient});
    }

    // 무패킷 시간 초과 후보는 World 가 이미 받은 그 사람의 패킷을 앞지르지 않는다(2차 리뷰 C1-02).
    // 클라이언트 패킷은 Gateway 단계 레인(owner = Gateway 세션) → 사람 레인 두 단계를 거치고 시각 갱신은 둘째 단계에서 한다.
    // Gateway 단계 레인이 밀린 동안(부하 적체, 디버거로 멈췄다 풀림) 받은 ping 이 그 레인에 줄 서 있고 시계가 timeout 을 넘긴 채 TIMER 가 돌면,
    // 예전에는 후보가 사람 레인에 바로 들어가 낡은 시각으로 다시 판정하고 살아 있는 클라이언트에 끊기를 지시했다.
    // TIMER·사람 레인은 돌고 Gateway 단계 레인만 막은 채 사람 레인이 받은 것을 다 처리한 뒤 푼다.
    TEST_F(WorldFlowMultiLaneTest, KeepAlivePickDoesNotOvertakePacketsQueuedInTheGatewayLane)
    {
        constexpr auto kTimeout = KeepAliveSettings{}.timeout;
        const auto gateway = GatewayOwner();
        const auto player = kPlayer.Value();
        ASSERT_NO_FATAL_FAILURE(ExpectDistinctLanes({gateway, static_cast<int64_t>(kLaneClient), player}));
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kLaneClient, kPlayer, "flow_keepalive_order"));
        (void)TakeGatewayDisconnects();

        AdvanceClock(kTimeout - std::chrono::seconds{1});
        {
            const auto hold = HoldBasic(Core::OwnerId{gateway});
            GatewaySendsFor(kLaneClient, Common::C2WPing{});   // World 가 받았지만 Gateway 단계 레인에 줄 서 있다
            AdvanceClock(std::chrono::seconds{1});                // 로그인 확정에서 timeout 이 지났다
            ASSERT_NO_FATAL_FAILURE(RunKeepAliveCheckWhileBasicIsHeld());
            ASSERT_NO_FATAL_FAILURE(ProbeBasicLane(Core::OwnerId{player}));   // 사람 레인에 이미 들어간 것은 다 돌았다
        }
        ASSERT_NO_FATAL_FAILURE(Pump());
        EXPECT_TRUE(TakeGatewayDisconnects().empty()) << "이미 받은 ping 보다 후보가 먼저 판정되면 살아 있는 클라이언트를 끊는다";
        ASSERT_NE(Player(kLaneClient), nullptr);
        EXPECT_FALSE(Player(kLaneClient)->IsDisconnectRequested());

        AdvanceClock(kTimeout);
        ASSERT_NO_FATAL_FAILURE(RunKeepAliveCheck());
        EXPECT_EQ(TakeGatewayDisconnects(), std::vector<uint64_t>{kLaneClient}) << "그 뒤 정말 조용하면 끊는다";
    }

    // 받침 자체: 레인 막기(HoldBasic)가 넣은 메시지는 레인별 메시지 수에 섞이지 않는다(리뷰 C1-02).
    // 막은 동안 넣은 제품 메시지만 그 주인의 레인에 세어진다.
    TEST_F(WorldFlowMultiLaneTest, LaneHoldIsNotCountedAsALaneMessage)
    {
        const auto gateway = GatewayOwner();
        const auto client = static_cast<int64_t>(kLaneClient);
        ASSERT_NO_FATAL_FAILURE(ExpectDistinctLanes({gateway, client}));

        {
            const auto hold = HoldBasic(Core::OwnerId{gateway});
        }
        ASSERT_NO_FATAL_FAILURE(Pump());
        EXPECT_EQ(TakeBasicLaneMessages(), Expect({})) << "막기만 하고 푼 레인은 0 이다";

        {
            const auto hold = HoldBasic(Core::OwnerId{gateway});
            ClientConnects(kLaneClient);
        }
        ASSERT_NO_FATAL_FAILURE(Pump());
        EXPECT_EQ(TakeBasicLaneMessages(), Expect({{gateway, 1}, {client, 1}})) << "막기는 빼고 접속 알림 두 단만 센다";
    }

    // 링크가 끊겨 World 가 대신 만드는 메시지도 그 사람의 레인(playerId)으로 간다: 존 링크 해제의 퇴장 완료,
    // Gateway 링크 해제의 접속 종료.
    TEST_F(WorldFlowMultiLaneTest, SynthesizedMessagesGoToThePlayerIdLane)
    {
        const auto gateway = GatewayOwner();
        const auto zone1 = SessionOwner(_zone1);
        const auto player = kPlayer.Value();
        ASSERT_NO_FATAL_FAILURE(ExpectDistinctLanes({gateway, zone1, static_cast<int64_t>(kLaneClient), player}));

        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kLaneClient, kPlayer, "flow_owner_link"));
        (void)TakeBasicLaneMessages();

        GatewayLinkCloses();
        ASSERT_NO_FATAL_FAILURE(Pump());
        EXPECT_EQ(TakeBasicLaneMessages(), Expect({{gateway, 1}, {player, 1}})) << "Gateway 해제가 만든 접속 종료는 playerId 주인";
        const auto leaving = Player(kLaneClient);
        ASSERT_NE(leaving, nullptr);
        EXPECT_TRUE(leaving->IsLeaving());

        ZoneLinkCloses(_zone1);
        ASSERT_NO_FATAL_FAILURE(Pump());
        EXPECT_EQ(TakeBasicLaneMessages(), Expect({{zone1, 1}, {player, 1}})) << "존 해제가 만든 퇴장 완료는 playerId 주인";
        EXPECT_EQ(Player(kLaneClient), nullptr);
    }

    // ── 7. G2WRelay 안쪽 대역 판정 ──────────────────────────────────────────────
    // World 가 봉투 안쪽을 처음 여는 자리(BasicProcessor::HandleFromClient)의 판정(리뷰 2차 C1-03). Gateway 판정을 거치지 않은 경로
    // (다른 Gateway 구현, 직접 접속 테스트)를 지키는 마지막 줄이다. 로그인한 사람의 봉투 안쪽이 클라이언트가 보내는 대역(C2Z·C2W)이
    // 아니면 존으로도 Gateway 로도 아무것도 나가지 않고 DB 요청도 없다 -- 버리기만 하고 접속은 그대로다.
    // 예전 판정(1~3999 전부 허용)이면 Z2CMoveNotify(1003)·W2CLogin(3002)이 판정을 지나고 C2W 분기에도 안 걸려 존 1 로 재전송돼
    // 이 테스트가 깨진다. W2ZEnterZone(6001)은 예전 판정에서도 버렸다. 끝의 C2ZMove 는 같은 사람·같은 길이 실제로 존까지 간다는 대조군이다.
    TEST_F(WorldFlowTest, RelayWhoseInnerIdIsNotAClientSendIdIsDroppedAtWorld)
    {
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kClient, kPlayer, "flow_inner_band"));
        (void)_tap.Take(_zone1);
        (void)_tap.Take(_zone2);
        (void)_tap.Take(_gateway);
        const auto dbRequests = DbRequests().size();

        const auto relayFromGateway = [this](const uint16_t innerId, const std::vector<byte>& innerPayload) {
            const auto relay = Common::WrapRelay(kClient, innerId, innerPayload);
            _gatewayHandler.OnPacket(_gateway,
                                     Core::PacketHeader{.bodySize = static_cast<uint32_t>(relay.size()),
                                                        .id = static_cast<uint16_t>(PacketId::G2WRelay)},
                                     relay);
        };

        for (const auto id : {PacketId::Z2CMoveNotify, PacketId::W2CLogin, PacketId::W2ZEnterZone})
        {
            const auto raw = std::to_underlying(id);
            relayFromGateway(raw, {byte{1}, byte{2}});
            ASSERT_NO_FATAL_FAILURE(Pump());
            EXPECT_TRUE(_tap.Take(_zone1).empty()) << "안쪽 id " << raw << " 가 존 1 로 갔다";
            EXPECT_TRUE(_tap.Take(_zone2).empty()) << "안쪽 id " << raw << " 가 존 2 로 갔다";
            EXPECT_TRUE(_tap.Take(_gateway).empty()) << "안쪽 id " << raw << " 에 Gateway 로 응답이 갔다";
        }
        EXPECT_EQ(DbRequests().size(), dbRequests) << "버린 패킷이 DB 요청을 만들었다";
        ASSERT_NE(Player(kClient), nullptr) << "버리기만 하고 접속은 그대로다";

        // 대조군: 같은 사람의 C2ZMove 는 그대로 존 1 로 간다. World 는 C2Z 를 해석하지 않으므로 안쪽은 위치 바이트(x, y)만 맞춘다.
        Core::ByteWriter move;
        move << 10.0f << 10.0f;
        relayFromGateway(std::to_underlying(PacketId::C2ZMove), move.TakeBuffer());
        ASSERT_NO_FATAL_FAILURE(Pump());
        const auto forwarded = TakeZoneStream(_zone1);
        ASSERT_EQ(forwarded.size(), 1u) << "대조군 C2ZMove 가 존 1 로 가지 않았다";
        EXPECT_EQ(forwarded[0].innerPacketId, PacketId::C2ZMove);
        EXPECT_EQ(forwarded[0].playerId, kPlayer.Value());
    }
}
