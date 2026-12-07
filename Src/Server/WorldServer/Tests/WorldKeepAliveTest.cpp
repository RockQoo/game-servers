#include "WorldFlowHarness.h"

// 무패킷 시간 초과(KeepAlive): 접속 뒤(로그인 전 포함 -- 접속 시각부터, 로그인 DB 왕복 중 제외) 클라이언트 패킷이 keepalive.timeout_ms
// (기본 13초) 동안 없으면 World 가 Gateway 에 끊기(W2GDisconnectClient)를 지시한다. 시계는 받침의 가짜 시계(AdvanceClock), 검사 만기는 RunKeepAliveCheck 가 TIMER 레인에 넣는다.
namespace WorldFlow
{
    using namespace std::chrono_literals;

    constexpr auto kTimeout = KeepAliveSettings{}.timeout;

    // 패킷 없이 timeout 이 지나면 그 접속에 끊기 지시가 하나 간다. 바로 앞(1ms 모자람)에서는 가지 않는다.
    // 지시는 한 번만 간다 -- Gateway 가 닫기 전 다음 검사에서 또 골라도 다시 보내지 않는다.
    TEST_F(WorldFlowTest, SilentLoggedInClientIsToldToDisconnectAfterTheTimeout)
    {
        constexpr Core::SessionId kClient = 10;
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kClient, PlayerId{1001}, "ka_silent"));
        (void)TakeGatewayDisconnects();

        AdvanceClock(kTimeout - 1ms);
        ASSERT_NO_FATAL_FAILURE(RunKeepAliveCheck());
        EXPECT_TRUE(TakeGatewayDisconnects().empty()) << "timeout 전에는 끊지 않는다";

        AdvanceClock(1ms);
        ASSERT_NO_FATAL_FAILURE(RunKeepAliveCheck());
        EXPECT_EQ(TakeGatewayDisconnects(), std::vector<uint64_t>{kClient}) << "timeout 이 되면 그 접속에 끊기 지시";

        AdvanceClock(1s);
        ASSERT_NO_FATAL_FAILURE(RunKeepAliveCheck());
        EXPECT_TRUE(TakeGatewayDisconnects().empty()) << "Gateway 가 닫기 전 다음 검사에서 두 번 보내지 않는다";
    }

    // 끊기 지시 뒤 Gateway 가 닫으면 평소 끊김 길(G2WClientDisconnected → 존에 퇴장 지시 → 퇴장 완료 → 캐시 삭제)을 탄다.
    // 정리 경로를 따로 만들지 않았는지 본다.
    TEST_F(WorldFlowTest, DisconnectAfterTheTimeoutGoesThroughTheUsualLeavePath)
    {
        constexpr Core::SessionId kClient = 11;
        const PlayerId playerId{1002};
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kClient, playerId, "ka_leave"));
        (void)TakeZoneStream(_zone1);

        AdvanceClock(kTimeout);
        ASSERT_NO_FATAL_FAILURE(RunKeepAliveCheck());
        ASSERT_EQ(TakeGatewayDisconnects(), std::vector<uint64_t>{kClient});
        EXPECT_NE(Player(kClient), nullptr) << "끊기 지시만으로는 지우지 않는다(Gateway 가 닫은 뒤 평소 길)";

        ClientDisconnects(kClient);   // Gateway 가 소켓을 닫고 보내는 접속 종료
        ASSERT_NO_FATAL_FAILURE(Pump());
        const auto leaves = Only(TakeZoneStream(_zone1), PacketId::W2ZLeaveZone);
        ASSERT_EQ(leaves.size(), 1u);
        EXPECT_EQ(leaves[0].As<Common::W2ZLeaveZone>().reason, Common::ELeaveReason::Disconnect);

        ZoneSendsFor(_zone1, playerId, kClient, Common::Z2WLeaveZoneDone{.zoneId = ZoneId{1}});
        ASSERT_NO_FATAL_FAILURE(Pump());
        EXPECT_EQ(Player(kClient), nullptr);
        EXPECT_EQ(Population(ZoneId{1}), 0);

        AdvanceClock(kTimeout);
        ASSERT_NO_FATAL_FAILURE(RunKeepAliveCheck());
        EXPECT_TRUE(TakeGatewayDisconnects().empty()) << "떠난 사람은 검사 대상이 아니다";
    }

    // 패킷이 오면 시각이 갱신되어 끊기지 않는다. ping(C2WPing, World 가 끝점)과 존으로 가는 패킷(C2Z, World 를 지나 릴레이) 둘 다 센다.
    TEST_F(WorldFlowTest, PacketsBeforeTheTimeoutKeepTheClientConnected)
    {
        constexpr Core::SessionId kClient = 12;
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kClient, PlayerId{1003}, "ka_ping"));
        (void)TakeGatewayDisconnects();

        AdvanceClock(kTimeout - 1s);
        GatewaySendsFor(kClient, Common::C2WPing{});
        ASSERT_NO_FATAL_FAILURE(Pump());
        AdvanceClock(kTimeout - 1s);
        ASSERT_NO_FATAL_FAILURE(RunKeepAliveCheck());
        EXPECT_TRUE(TakeGatewayDisconnects().empty()) << "ping 이 시각을 갱신해야 한다(로그인 뒤 timeout 의 두 배 가까이 지남)";

        GatewaySendsFor(kClient, Common::C2ZEcho{.data = {std::byte{1}}});
        ASSERT_NO_FATAL_FAILURE(Pump());
        AdvanceClock(kTimeout - 1s);
        ASSERT_NO_FATAL_FAILURE(RunKeepAliveCheck());
        EXPECT_TRUE(TakeGatewayDisconnects().empty()) << "존으로 가는 패킷도 시각을 갱신해야 한다";

        AdvanceClock(1s);
        ASSERT_NO_FATAL_FAILURE(RunKeepAliveCheck());
        EXPECT_EQ(TakeGatewayDisconnects(), std::vector<uint64_t>{kClient}) << "마지막 패킷에서 timeout 이 지나면 끊는다";
    }

    // ping 은 시각만 갱신한다: 존으로 넘기지 않고 클라이언트에 응답도 보내지 않는다.
    TEST_F(WorldFlowTest, PingIsNeitherRelayedToTheZoneNorAnswered)
    {
        constexpr Core::SessionId kClient = 13;
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kClient, PlayerId{1004}, "ka_quiet"));
        (void)TakeZoneStream(_zone1);
        (void)TakeGateway();

        GatewaySendsFor(kClient, Common::C2WPing{});
        ASSERT_NO_FATAL_FAILURE(Pump());
        EXPECT_TRUE(TakeZoneStream(_zone1).empty());
        EXPECT_TRUE(TakeGateway().empty());
    }

    // ── 로그인 전 연결(리뷰 C1-01) ──────────────────────────────────────────────
    // Gateway 는 첫 패킷이 오면 접속 직후 시간 초과 표에서 뺀다. 그 뒤 로그인하지 않고 조용한 연결은 World 가 같은 timeout 으로 끊는다.

    // 첫 패킷으로 ping 하나만 보내고 조용한 연결. 마지막 수신(ping)에서 timeout 이 지나면 끊기 지시가 한 번 가고,
    // Gateway 가 닫으면 평소 끊김 길(로그인 전이라 바로 지움)을 탄다.
    TEST_F(WorldFlowTest, ClientThatPingsOnceWithoutLoggingInIsToldToDisconnect)
    {
        constexpr Core::SessionId kClient = 20;
        ClientConnects(kClient);
        ASSERT_NO_FATAL_FAILURE(Pump());
        AdvanceClock(1s);
        GatewaySendsFor(kClient, Common::C2WPing{});
        ASSERT_NO_FATAL_FAILURE(Pump());

        AdvanceClock(kTimeout - 1ms);
        ASSERT_NO_FATAL_FAILURE(RunKeepAliveCheck());
        EXPECT_TRUE(TakeGatewayDisconnects().empty()) << "마지막 수신(ping)에서 timeout 전에는 끊지 않는다";

        AdvanceClock(1ms);
        ASSERT_NO_FATAL_FAILURE(RunKeepAliveCheck());
        EXPECT_EQ(TakeGatewayDisconnects(), std::vector<uint64_t>{kClient}) << "로그인하지 않고 조용한 연결도 끊는다";

        AdvanceClock(1s);
        ASSERT_NO_FATAL_FAILURE(RunKeepAliveCheck());
        EXPECT_TRUE(TakeGatewayDisconnects().empty()) << "두 번 보내지 않는다";

        ClientDisconnects(kClient);   // Gateway 가 닫고 보내는 접속 종료
        ASSERT_NO_FATAL_FAILURE(Pump());
        EXPECT_EQ(Player(kClient), nullptr) << "로그인 전 연결은 평소 길대로 바로 지운다";
    }

    // 접속만 하고 아무것도 보내지 않는 연결은 접속 시각부터 센다(Gateway 의 접속 직후 5초가 먼저 끊지만, 그 설정을 꺼도 남지 않는다).
    TEST_F(WorldFlowTest, ClientThatNeverSendsIsCountedFromTheConnection)
    {
        constexpr Core::SessionId kClient = 21;
        ClientConnects(kClient);
        ASSERT_NO_FATAL_FAILURE(Pump());

        AdvanceClock(kTimeout - 1ms);
        ASSERT_NO_FATAL_FAILURE(RunKeepAliveCheck());
        EXPECT_TRUE(TakeGatewayDisconnects().empty());

        AdvanceClock(1ms);
        ASSERT_NO_FATAL_FAILURE(RunKeepAliveCheck());
        EXPECT_EQ(TakeGatewayDisconnects(), std::vector<uint64_t>{kClient});
    }

    // 틀린 비밀번호로 로그인 한 번 → 실패 응답 → 조용함: 끊는다. DB 가 timeout 넘게 느려도 왕복 중에는 끊지 않고,
    // 실패 응답 직후에도 끊지 않는다 -- 로그인의 결말(실패)부터 다시 센다(로그인 패킷 시각부터 세면 응답과 거의 같이 끊긴다).
    TEST_F(WorldFlowTest, ClientSilentAfterAFailedLoginIsToldToDisconnect)
    {
        constexpr Core::SessionId kClient = 22;
        ClientConnects(kClient);
        ASSERT_NO_FATAL_FAILURE(Pump());
        GatewaySendsFor(kClient, Common::C2WLogin{.playerName = "ka_wrong", .password = "not-the-password"});
        ASSERT_NO_FATAL_FAILURE(Pump());
        size_t select = 0;
        ASSERT_NO_FATAL_FAILURE(LastDbRequestCalling("dbo.usp_players_select", select));

        AdvanceClock(kTimeout + 1s);   // DB 가 느리다
        ASSERT_NO_FATAL_FAILURE(RunKeepAliveCheck());
        EXPECT_TRUE(TakeGatewayDisconnects().empty()) << "로그인 DB 왕복 중에는 끊지 않는다";

        ASSERT_NO_FATAL_FAILURE(CompleteDb(select, SelectResult(PlayerId{1100}, "ka_wrong")));
        const auto results = LoginResults(TakeGateway(), kClient);
        ASSERT_EQ(results.size(), 1u);
        EXPECT_EQ(results[0].errorCode, EErrorCode::LoginWrongPassword);

        ASSERT_NO_FATAL_FAILURE(RunKeepAliveCheck());
        EXPECT_TRUE(TakeGatewayDisconnects().empty()) << "실패 응답 직후에는 끊지 않는다(다시 시도할 시간)";

        AdvanceClock(kTimeout);
        ASSERT_NO_FATAL_FAILURE(RunKeepAliveCheck());
        EXPECT_EQ(TakeGatewayDisconnects(), std::vector<uint64_t>{kClient}) << "실패 뒤 timeout 동안 조용하면 끊는다";
    }

    // 로그인 DB 왕복 중(콘텐츠 적재 보류)인 연결은 아무리 지나도 끊지 않는다. 적재가 끝나면 그때부터 센다.
    TEST_F(WorldFlowTest, ClientStillLoggingInIsNotCut)
    {
        constexpr Core::SessionId kLoggingIn = 15;
        const PlayerId playerId{1005};
        ClientConnects(kLoggingIn);
        ASSERT_NO_FATAL_FAILURE(Pump());
        ASSERT_NO_FATAL_FAILURE(LoginUntilLoad(kLoggingIn, playerId, "ka_loading"));   // 콘텐츠 적재가 보류된 채
        (void)TakeGatewayDisconnects();

        AdvanceClock(kTimeout * 10);
        ASSERT_NO_FATAL_FAILURE(RunKeepAliveCheck());
        EXPECT_TRUE(TakeGatewayDisconnects().empty());

        size_t load = 0;
        ASSERT_NO_FATAL_FAILURE(LastDbRequestCalling("dbo.usp_players_load", load));
        ASSERT_NO_FATAL_FAILURE(CompleteDb(load, LoadResult()));
        ASSERT_NE(_playerManager->Get(playerId), nullptr);
        AdvanceClock(kTimeout - 1ms);
        ASSERT_NO_FATAL_FAILURE(RunKeepAliveCheck());
        EXPECT_TRUE(TakeGatewayDisconnects().empty()) << "로그인 확정부터 센다";
        AdvanceClock(1ms);
        ASSERT_NO_FATAL_FAILURE(RunKeepAliveCheck());
        EXPECT_EQ(TakeGatewayDisconnects(), std::vector<uint64_t>{kLoggingIn});
    }

    // ── 느린 로그인 직후(리뷰 C1-02) ────────────────────────────────────────────
    // 인증 플래그(CompleteAuth, DB 레인)가 켜진 순간 TIMER 가 보면, 마지막 수신 시각이 아직 로그인 패킷 시각이면 후보로 고른다.
    // 콘텐츠 적재가 timeout 넘게 걸린 로그인에서 그 창을 고정한다: BASIC 을 막아 LoginSuccess 를 세워 둔 채 적재를 끝내고 TIMER 를 돌린다.
    TEST_F(WorldFlowTest, SlowLoginIsNotPickedTheMomentItIsAuthenticated)
    {
        constexpr Core::SessionId kClient = 17;
        const PlayerId playerId{1007};
        ClientConnects(kClient);
        ASSERT_NO_FATAL_FAILURE(Pump());
        ASSERT_NO_FATAL_FAILURE(LoginUntilLoad(kClient, playerId, "ka_slow_load"));
        size_t load = 0;
        ASSERT_NO_FATAL_FAILURE(LastDbRequestCalling("dbo.usp_players_load", load));
        AdvanceClock(kTimeout + 1s);   // 콘텐츠 적재가 느리다(db.max_attempts 재시도 등)

        {
            const auto hold = HoldBasic();
            ASSERT_NO_FATAL_FAILURE(CompleteDbWhileBasicIsHeld(load, LoadResult()));   // CompleteAuth 까지, LoginSuccess 는 막힌 뒤에 줄 선다
            ASSERT_NE(_playerManager->Get(playerId), nullptr) << "인증이 확정됐다";
            (void)TakeBasicMessageCount();
            ASSERT_NO_FATAL_FAILURE(RunKeepAliveCheckWhileBasicIsHeld());
            EXPECT_EQ(TakeBasicMessageCount(), 0u) << "인증이 보이는 순간 마지막 수신 시각도 새것이라 TIMER 가 후보로 고르지 않는다";
        }
        ASSERT_NO_FATAL_FAILURE(Pump());
        EXPECT_TRUE(TakeGatewayDisconnects().empty());
    }

    // 같은 창에서 TIMER 가 고른 후보가 LoginSuccess 보다 먼저 그 사람 레인에 줄 섰다고 치고(직접 넣는다) 레인의 다시 보기를 본다:
    // 시각이 인증과 함께 새로 섰으므로 방금 로그인한 사람에게 끊기 지시가 가지 않는다.
    TEST_F(WorldFlowTest, TimeoutPickQueuedBeforeLoginSuccessDoesNotCutTheNewLogin)
    {
        constexpr Core::SessionId kClient = 18;
        const PlayerId playerId{1008};
        ClientConnects(kClient);
        ASSERT_NO_FATAL_FAILURE(Pump());
        ASSERT_NO_FATAL_FAILURE(LoginUntilLoad(kClient, playerId, "ka_slow_pick"));
        size_t load = 0;
        ASSERT_NO_FATAL_FAILURE(LastDbRequestCalling("dbo.usp_players_load", load));
        AdvanceClock(kTimeout + 1s);

        {
            const auto hold = HoldBasic();
            Core::PushMsg<Core::EProducerType::Basic>(EWorldMsg::KeepAliveExpired, Ids().main, Core::OwnerId{playerId.Value()},
                                                      KeepAliveExpiredBody{.clientSessionId = kClient});
            ASSERT_NO_FATAL_FAILURE(CompleteDbWhileBasicIsHeld(load, LoadResult()));
        }
        ASSERT_NO_FATAL_FAILURE(Pump());
        EXPECT_TRUE(TakeGatewayDisconnects().empty()) << "방금 로그인한 사람에게 끊기 지시가 가면 안 된다";
        EXPECT_NE(_playerManager->Get(playerId), nullptr);
    }

    // ── 끊기 지시 뒤 다시 고르기(리뷰 C1-04) ────────────────────────────────────
    // 지시를 보낸 사람은 Gateway 가 닫아 접속 종료가 돌아올 때까지 TIMER 가 매 검사 다시 후보로 넣지 않는다(레인 메시지 0).
    TEST_F(WorldFlowTest, ClientAlreadyToldToDisconnectIsNotPickedAgain)
    {
        constexpr Core::SessionId kClient = 19;
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kClient, PlayerId{1009}, "ka_once"));
        AdvanceClock(kTimeout);
        ASSERT_NO_FATAL_FAILURE(RunKeepAliveCheck());
        ASSERT_EQ(TakeGatewayDisconnects(), std::vector<uint64_t>{kClient});
        (void)TakeBasicMessageCount();

        for (int32_t check = 0; check < 3; ++check)
        {
            AdvanceClock(1s);
            ASSERT_NO_FATAL_FAILURE(RunKeepAliveCheck());
        }
        EXPECT_EQ(TakeBasicMessageCount(), 0u) << "끊기를 지시한 사람은 다시 후보로 넣지 않는다";
        EXPECT_TRUE(TakeGatewayDisconnects().empty());
    }

    // ── 존 이동·재로그인·끈 설정(리뷰 C1-06) ────────────────────────────────────

    // 존 이동(핸드오프) 중 timeout: 존 이동은 클라이언트 패킷이 아니라 시각을 갱신하지 않으므로 끊기 지시가 간다. 그 뒤 Gateway 가 닫으면
    // 두 단계 퇴장이 이동한 존(존 2)으로 가고, 떠난 존(존 1)의 존 이동 퇴장 완료로는 지우지 않으며 존 2 의 퇴장 완료에 지운다.
    TEST_F(WorldFlowTest, TimeoutDuringHandoffLeavesThroughTheTargetZone)
    {
        constexpr Core::SessionId kClient = 30;
        const PlayerId playerId{1030};
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kClient, playerId, "ka_handoff"));
        (void)TakeZoneStream(_zone1);

        AdvanceClock(kTimeout);
        ZoneSendsFor(_zone1, playerId, kClient, Common::Z2WZoneTransfer{.zoneId = ZoneId{1}, .x = 101.0f, .y = 50.0f});
        ASSERT_NO_FATAL_FAILURE(Pump());
        EXPECT_EQ(Population(ZoneId{2}), 1);
        ASSERT_NO_FATAL_FAILURE(RunKeepAliveCheck());
        EXPECT_EQ(TakeGatewayDisconnects(), std::vector<uint64_t>{kClient}) << "존 이동 중에도 클라이언트 패킷이 없으면 끊는다";

        ClientDisconnects(kClient);
        ASSERT_NO_FATAL_FAILURE(Pump());
        const auto fromSource = Only(TakeZoneStream(_zone1), PacketId::W2ZLeaveZone);
        ASSERT_EQ(fromSource.size(), 1u);
        EXPECT_EQ(fromSource[0].As<Common::W2ZLeaveZone>().reason, Common::ELeaveReason::Handoff);
        const auto toTarget = TakeZoneStream(_zone2);
        ASSERT_EQ(toTarget.size(), 2u);
        EXPECT_EQ(toTarget[0].innerPacketId, PacketId::W2ZEnterZone);
        EXPECT_EQ(toTarget[1].innerPacketId, PacketId::W2ZLeaveZone);
        EXPECT_EQ(toTarget[1].As<Common::W2ZLeaveZone>().reason, Common::ELeaveReason::Disconnect);

        ZoneSendsFor(_zone1, playerId, kClient, Common::Z2WLeaveZoneDone{.zoneId = ZoneId{1}});
        ASSERT_NO_FATAL_FAILURE(Pump());
        ASSERT_NE(Player(kClient), nullptr) << "떠난 존의 존 이동 퇴장 완료로는 지우지 않는다";
        ZoneSendsFor(_zone2, playerId, kClient, Common::Z2WLeaveZoneDone{.zoneId = ZoneId{2}});
        ASSERT_NO_FATAL_FAILURE(Pump());
        EXPECT_EQ(Player(kClient), nullptr);
        EXPECT_EQ(Population(ZoneId{1}), 0);
        EXPECT_EQ(Population(ZoneId{2}), 0);

        AdvanceClock(kTimeout);
        ASSERT_NO_FATAL_FAILURE(RunKeepAliveCheck());
        EXPECT_TRUE(TakeGatewayDisconnects().empty());
    }

    // 끊기 지시 → 닫힘 → 퇴장 완료 전 같은 계정 재로그인은 LoginPreviousSessionClosing(306)으로 거절되고, 퇴장 완료 뒤 다시 하면 들어간다.
    // 새 접속은 새 PlayerInfo 라 앞 접속의 "끊기 요청함"을 물려받지 않고, 시각은 새 로그인 확정부터 센다.
    TEST_F(WorldFlowTest, SameAccountLoggingInAgainAfterATimeoutStartsFresh)
    {
        constexpr Core::SessionId kOld = 31;
        constexpr Core::SessionId kNew = 32;
        const PlayerId playerId{1031};
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kOld, playerId, "ka_again"));
        (void)TakeZoneStream(_zone1);
        AdvanceClock(kTimeout);
        ASSERT_NO_FATAL_FAILURE(RunKeepAliveCheck());
        ASSERT_EQ(TakeGatewayDisconnects(), std::vector<uint64_t>{kOld});

        ClientDisconnects(kOld);
        ClientConnects(kNew);
        ASSERT_NO_FATAL_FAILURE(Pump());
        ASSERT_NO_FATAL_FAILURE(LoginUntilLoad(kNew, playerId, "ka_again"));
        const auto refused = LoginResults(TakeGateway(), kNew);
        ASSERT_EQ(refused.size(), 1u);
        EXPECT_EQ(refused[0].errorCode, EErrorCode::LoginPreviousSessionClosing);

        ZoneSendsFor(_zone1, playerId, kOld, Common::Z2WLeaveZoneDone{.zoneId = ZoneId{1}});
        ASSERT_NO_FATAL_FAILURE(Pump());
        ASSERT_EQ(Player(kOld), nullptr);

        AdvanceClock(kTimeout / 2);
        ASSERT_NO_FATAL_FAILURE(LoginUntilLoad(kNew, playerId, "ka_again"));
        size_t load = 0;
        ASSERT_NO_FATAL_FAILURE(LastDbRequestCalling("dbo.usp_players_load", load));
        ASSERT_NO_FATAL_FAILURE(CompleteDb(load, LoadResult()));
        ASSERT_NE(_playerManager->Get(playerId), nullptr);
        EXPECT_EQ(_playerManager->Get(playerId)->clientSessionId, kNew);

        AdvanceClock(kTimeout - 1ms);
        ASSERT_NO_FATAL_FAILURE(RunKeepAliveCheck());
        EXPECT_TRUE(TakeGatewayDisconnects().empty()) << "새 접속은 새 로그인 확정부터 센다";
        AdvanceClock(1ms);
        ASSERT_NO_FATAL_FAILURE(RunKeepAliveCheck());
        EXPECT_EQ(TakeGatewayDisconnects(), std::vector<uint64_t>{kNew}) << "앞 접속의 끊기 요청 표시를 물려받지 않아 새 접속도 끊긴다";
    }

    // keepalive.timeout_ms 0 = 끈다: 로그인한 사람도 로그인 전 연결도 아무리 지나도 끊지 않고, TIMER 가 후보도 넣지 않는다.
    class WorldFlowKeepAliveOffTest : public WorldFlowTest
    {
    protected:
        [[nodiscard]] KeepAliveSettings KeepAlive() const override { return KeepAliveSettings{.timeout = 0ms}; }
    };

    TEST_F(WorldFlowKeepAliveOffTest, NothingIsCutWhenTheTimeoutIsZero)
    {
        constexpr Core::SessionId kLoggedIn = 40;
        constexpr Core::SessionId kBeforeLogin = 41;
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kLoggedIn, PlayerId{1040}, "ka_off"));
        ClientConnects(kBeforeLogin);
        GatewaySendsFor(kBeforeLogin, Common::C2WPing{});
        ASSERT_NO_FATAL_FAILURE(Pump());
        (void)TakeBasicMessageCount();

        AdvanceClock(std::chrono::hours{1});
        ASSERT_NO_FATAL_FAILURE(RunKeepAliveCheck());
        EXPECT_TRUE(TakeGatewayDisconnects().empty());
        EXPECT_EQ(TakeBasicMessageCount(), 0u) << "끈 설정이면 후보도 넣지 않는다";
    }

    // TIMER 가 고른 뒤 그 사람 레인에서 판정을 다시 한다(TIMER 는 원자값을 낡게 볼 수 있다). 늦게 도착한 후보 메시지를 직접 넣어 본다:
    //   고른 뒤 패킷이 와 시각이 갱신됐으면 끊지 않는다 / 고를 때의 접속이 지금 접속과 다르면(같은 계정이 다시 들어옴) 끊지 않는다.
    TEST_F(WorldFlowTest, LaneRecheckDropsAStaleTimeoutPick)
    {
        constexpr Core::SessionId kClient = 16;
        const PlayerId playerId{1006};
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kClient, playerId, "ka_recheck"));
        (void)TakeGatewayDisconnects();

        AdvanceClock(kTimeout);
        GatewaySendsFor(kClient, Common::C2WPing{});   // TIMER 가 고른 뒤 도착한 ping 이라 치자
        ASSERT_NO_FATAL_FAILURE(Pump());
        Core::PushMsg<Core::EProducerType::Basic>(EWorldMsg::KeepAliveExpired, Ids().main, Core::OwnerId{playerId.Value()},
                                                  KeepAliveExpiredBody{.clientSessionId = kClient});
        ASSERT_NO_FATAL_FAILURE(Pump());
        EXPECT_TRUE(TakeGatewayDisconnects().empty()) << "그 사람 레인이 다시 보면 ping 으로 시각이 갱신돼 있다";

        AdvanceClock(kTimeout);
        Core::PushMsg<Core::EProducerType::Basic>(EWorldMsg::KeepAliveExpired, Ids().main, Core::OwnerId{playerId.Value()},
                                                  KeepAliveExpiredBody{.clientSessionId = kClient + 100});
        ASSERT_NO_FATAL_FAILURE(Pump());
        EXPECT_TRUE(TakeGatewayDisconnects().empty()) << "고를 때의 접속이 지금 접속이 아니면 끊지 않는다";

        Core::PushMsg<Core::EProducerType::Basic>(EWorldMsg::KeepAliveExpired, Ids().main, Core::OwnerId{playerId.Value()},
                                                  KeepAliveExpiredBody{.clientSessionId = kClient});
        ASSERT_NO_FATAL_FAILURE(Pump());
        EXPECT_EQ(TakeGatewayDisconnects(), std::vector<uint64_t>{kClient}) << "지금 접속이고 시간 초과면 끊는다";
    }

    // ── 같은 계정의 새 로그인과 살아 있는 옛 접속(2차 리뷰 C1-01, 4차 리뷰 C1-01·C1-02) ─────────────
    // 클라이언트가 죽어(반쯤 열린 연결) 사용자가 timeout 안에 다시 로그인한 경우다. 예전에는 옛 접속이 떠나는 중이 아니면 새 로그인이 통과해
    // 두 접속이 같은 존에 함께 들었다. 존은 playerId 하나에 Player 하나라 새 접속의 입장을 "되돌아온 같은 사람"으로 보고 옛 접속의 Player 를
    // 그대로 썼고(통지가 옛 접속으로 간다), KeepAlive 가 옛 접속을 끊으면 그 퇴장(W2ZLeaveZone, 옛 접속 id)이 존에서 playerId 로 그 Player 를
    // 지워 새 접속은 World 에선 존에 있는데 존에는 없는 채 멈췄다(ZoneFlowTest DISABLED_SecondConnectionOfTheSameAccountSurvivesTheOldConnectionsLeave).
    // 이제 새 로그인은 옛 접속에 끊기를 지시하고(한 번만) 306 으로 거절된다. 옛 접속이 평소 두 단계 퇴장을 마친 뒤 다시 하면 들어가고, 새 접속의
    // 입장·릴레이는 새 접속 id 로 그 존에 간다. 끊기를 지시한 옛 접속은 TIMER 가 다시 후보로 넣지 않는다.
    TEST_F(WorldFlowTest, SameAccountLoginCutsTheOldConnectionAndEntersAfterItLeaves)
    {
        constexpr Core::SessionId kOld = 33;
        constexpr Core::SessionId kNew = 34;
        const PlayerId playerId{1033};
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kOld, playerId, "ka_stale"));
        (void)TakeZoneStream(_zone1);
        (void)TakeGatewayAll();

        ClientConnects(kNew);
        ASSERT_NO_FATAL_FAILURE(Pump());
        const auto requestsBefore = DbRequests().size();
        ASSERT_NO_FATAL_FAILURE(LoginUntilLoad(kNew, playerId, "ka_stale"));
        auto sent = TakeGatewayAll();
        EXPECT_EQ(sent.disconnects, std::vector<uint64_t>{kOld}) << "새 로그인이 살아 있는 옛 접속에 끊기를 지시한다";
        auto results = LoginResults(sent.relays, kNew);
        ASSERT_EQ(results.size(), 1u);
        EXPECT_EQ(results[0].errorCode, EErrorCode::LoginPreviousSessionClosing);
        EXPECT_EQ(DbRequests().size(), requestsBefore + 1) << "이름 조회만 나가고 콘텐츠 적재는 나가지 않는다";
        ASSERT_NE(Player(kOld), nullptr);
        EXPECT_TRUE(Player(kOld)->IsDisconnectRequested());
        EXPECT_EQ(_playerManager->Get(playerId)->clientSessionId, kOld) << "playerId 색인은 아직 옛 접속";

        // 옛 접속이 닫히기 전에 다시 해도 거절만 하고 끊기는 다시 보내지 않는다.
        ASSERT_NO_FATAL_FAILURE(LoginUntilLoad(kNew, playerId, "ka_stale"));
        sent = TakeGatewayAll();
        EXPECT_TRUE(sent.disconnects.empty()) << "끊기 지시는 한 번";
        results = LoginResults(sent.relays, kNew);
        ASSERT_EQ(results.size(), 1u);
        EXPECT_EQ(results[0].errorCode, EErrorCode::LoginPreviousSessionClosing);

        // 끊기를 지시한 옛 접속은 TIMER 가 다시 후보로 넣지 않는다(새 접속은 ping 으로 살아 있다).
        (void)TakeBasicMessageCount();
        for (int32_t check = 0; check < 3; ++check)
        {
            AdvanceClock(kTimeout);
            GatewaySendsFor(kNew, Common::C2WPing{});
            ASSERT_NO_FATAL_FAILURE(Pump());
            (void)TakeBasicMessageCount();   // ping 자체
            ASSERT_NO_FATAL_FAILURE(RunKeepAliveCheck());
            EXPECT_EQ(TakeBasicMessageCount(), 0u) << "끊기를 지시한 옛 접속을 다시 후보로 넣지 않는다";
        }
        EXPECT_TRUE(TakeGatewayDisconnects().empty());

        // 옛 접속이 닫힌다 -> 평소 두 단계 퇴장. 그 사이 다시 해도 거절된다.
        ClientDisconnects(kOld);
        ASSERT_NO_FATAL_FAILURE(Pump());
        const auto leaves = Only(TakeZoneStream(_zone1), PacketId::W2ZLeaveZone);
        ASSERT_EQ(leaves.size(), 1u);
        EXPECT_EQ(leaves[0].playerId, playerId.Value());
        EXPECT_EQ(leaves[0].clientSessionId, kOld);
        ASSERT_NO_FATAL_FAILURE(LoginUntilLoad(kNew, playerId, "ka_stale"));
        sent = TakeGatewayAll();
        EXPECT_TRUE(sent.disconnects.empty());
        results = LoginResults(sent.relays, kNew);
        ASSERT_EQ(results.size(), 1u);
        EXPECT_EQ(results[0].errorCode, EErrorCode::LoginPreviousSessionClosing);

        ZoneSendsFor(_zone1, playerId, kOld, Common::Z2WLeaveZoneDone{.zoneId = ZoneId{1}});
        ASSERT_NO_FATAL_FAILURE(Pump());
        ASSERT_EQ(Player(kOld), nullptr);
        EXPECT_EQ(Population(ZoneId{1}), 0);

        // 퇴장 뒤 다시 하면 들어가고, 그 존에는 새 접속 id 로 입장·릴레이가 간다.
        ASSERT_NO_FATAL_FAILURE(LoginUntilLoad(kNew, playerId, "ka_stale"));
        size_t load = 0;
        ASSERT_NO_FATAL_FAILURE(LastDbRequestCalling("dbo.usp_players_load", load));
        ASSERT_NO_FATAL_FAILURE(CompleteDb(load, LoadResult()));
        ASSERT_NE(_playerManager->Get(playerId), nullptr);
        EXPECT_EQ(_playerManager->Get(playerId)->clientSessionId, kNew);
        EXPECT_EQ(Population(ZoneId{1}), 1);
        const auto enters = Only(TakeZoneStream(_zone1), PacketId::W2ZEnterZone);
        ASSERT_EQ(enters.size(), 1u);
        EXPECT_EQ(enters[0].clientSessionId, kNew);

        GatewaySendsFor(kNew, Common::C2ZEcho{});
        ASSERT_NO_FATAL_FAILURE(Pump());
        const auto relays = Only(TakeZoneStream(_zone1), PacketId::C2ZEcho);
        ASSERT_EQ(relays.size(), 1u) << "새 접속의 존 패킷이 그 존으로 간다";
        EXPECT_EQ(relays[0].playerId, playerId.Value());
        EXPECT_EQ(relays[0].clientSessionId, kNew);
        EXPECT_FALSE(Player(kNew)->IsDisconnectRequested());
    }

    // 같은 계정의 두 접속이 동시에 로그인하면 둘 다 적재 전 검사(각자의 clientSessionId DB 레인)를 지난다. 인증 확정 직전 검사(playerId DB 레인,
    // 같은 계정끼리 줄 선다)가 뒤에 온 쪽을 거절하고 먼저 들어간 접속을 끊어, 둘이 함께 존에 들지 않는다.
    TEST_F(WorldFlowTest, SimultaneousLoginsOfTheSameAccountDoNotBothEnter)
    {
        constexpr Core::SessionId kFirst = 36;
        constexpr Core::SessionId kSecond = 37;
        const PlayerId playerId{1036};
        ClientConnects(kFirst);
        ClientConnects(kSecond);
        ASSERT_NO_FATAL_FAILURE(Pump());
        (void)TakeZoneStream(_zone1);
        const auto base = DbRequests().size();
        GatewaySendsFor(kFirst, Common::C2WLogin{.playerName = "ka_twin", .password = std::string(kPassword)});
        GatewaySendsFor(kSecond, Common::C2WLogin{.playerName = "ka_twin", .password = std::string(kPassword)});
        ASSERT_NO_FATAL_FAILURE(Pump());
        ASSERT_EQ(DbRequests().size(), base + 2) << "이름 조회 둘";
        ASSERT_NO_FATAL_FAILURE(CompleteDb(base, SelectResult(playerId, "ka_twin")));
        ASSERT_NO_FATAL_FAILURE(CompleteDb(base + 1, SelectResult(playerId, "ka_twin")));
        ASSERT_EQ(DbRequests().size(), base + 4) << "둘 다 적재 전 검사를 지나 적재가 둘 나간다";
        ASSERT_TRUE(DbRequests().at(base + 2).Calls("dbo.usp_players_load"));
        ASSERT_TRUE(DbRequests().at(base + 3).Calls("dbo.usp_players_load"));
        (void)TakeGatewayAll();

        ASSERT_NO_FATAL_FAILURE(CompleteDb(base + 2, LoadResult()));
        ASSERT_NO_FATAL_FAILURE(CompleteDb(base + 3, LoadResult()));

        const auto sent = TakeGatewayAll();
        const auto first = Player(kFirst);
        const auto second = Player(kSecond);
        ASSERT_NE(first, nullptr);
        ASSERT_NE(second, nullptr);
        EXPECT_TRUE(first->IsAuthenticated() != second->IsAuthenticated()) << "한쪽만 인증된다";
        const auto winner = first->IsAuthenticated() ? kFirst : kSecond;
        const auto loser = winner == kFirst ? kSecond : kFirst;
        EXPECT_EQ(sent.disconnects, std::vector<uint64_t>{winner}) << "뒤에 온 로그인이 먼저 들어간 접속을 끊는다";
        const auto refused = LoginResults(sent.relays, loser);
        ASSERT_EQ(refused.size(), 1u);
        EXPECT_EQ(refused[0].errorCode, EErrorCode::LoginPreviousSessionClosing);
        EXPECT_EQ(Population(ZoneId{1}), 1);
        auto zoneFrames = TakeZoneStream(_zone1);
        EXPECT_EQ(Only(zoneFrames, PacketId::W2ZEnterZone).size(), 1u) << "존 입장은 하나뿐";

        // 5차 리뷰 C1-05: 이 결말은 "둘 다 한 번씩 실패"다 -- 이긴 쪽은 로그인 성공(0)을 받은 직후 끊기고, 진 쪽은 306 을 받는다.
        // 클라이언트·봇은 306 이면 잠시 뒤 같은 연결로 다시 보내므로(LoginRetry) 진 쪽이 이긴 쪽의 퇴장 뒤에 들어간다.
        const auto winnerResults = LoginResults(sent.relays, winner);
        ASSERT_EQ(winnerResults.size(), 1u);
        EXPECT_EQ(winnerResults[0].errorCode, EErrorCode::Success) << "이긴 쪽은 성공을 받는다(그 뒤 끊긴다)";

        // 이긴 쪽 Gateway 가 닫는다 -> 평소 두 단계 퇴장. 존에는 입장 다음에 퇴장이 간다.
        ClientDisconnects(winner);
        ASSERT_NO_FATAL_FAILURE(Pump());
        std::ranges::move(TakeZoneStream(_zone1), std::back_inserter(zoneFrames));
        ASSERT_EQ(zoneFrames.size(), 2u);
        EXPECT_EQ(zoneFrames[0].innerPacketId, PacketId::W2ZEnterZone);
        EXPECT_EQ(zoneFrames[1].innerPacketId, PacketId::W2ZLeaveZone);
        EXPECT_EQ(zoneFrames[0].clientSessionId, winner);
        EXPECT_EQ(zoneFrames[1].clientSessionId, winner);

        // 퇴장이 끝나기 전 진 쪽이 다시 보내면 또 306(끊기는 이미 지시돼 다시 보내지 않는다).
        ASSERT_NO_FATAL_FAILURE(LoginUntilLoad(loser, playerId, "ka_twin"));
        auto again = TakeGatewayAll();
        EXPECT_TRUE(again.disconnects.empty());
        ASSERT_EQ(LoginResults(again.relays, loser).size(), 1u);
        EXPECT_EQ(LoginResults(again.relays, loser)[0].errorCode, EErrorCode::LoginPreviousSessionClosing);

        ZoneSendsFor(_zone1, playerId, winner, Common::Z2WLeaveZoneDone{.zoneId = ZoneId{1}});
        ASSERT_NO_FATAL_FAILURE(Pump());
        EXPECT_EQ(Player(winner), nullptr);
        EXPECT_EQ(Population(ZoneId{1}), 0);

        // 퇴장 뒤 진 쪽의 다시 보내기는 들어간다(같은 연결).
        ASSERT_NO_FATAL_FAILURE(LoginUntilLoad(loser, playerId, "ka_twin"));
        size_t load = 0;
        ASSERT_NO_FATAL_FAILURE(LastDbRequestCalling("dbo.usp_players_load", load));
        ASSERT_NO_FATAL_FAILURE(CompleteDb(load, LoadResult()));
        again = TakeGatewayAll();
        EXPECT_TRUE(again.disconnects.empty());
        ASSERT_EQ(LoginResults(again.relays, loser).size(), 1u);
        EXPECT_EQ(LoginResults(again.relays, loser)[0].errorCode, EErrorCode::Success);
        EXPECT_EQ(_playerManager->Get(playerId)->clientSessionId, loser);
        EXPECT_EQ(Population(ZoneId{1}), 1);
        const auto enters = Only(TakeZoneStream(_zone1), PacketId::W2ZEnterZone);
        ASSERT_EQ(enters.size(), 1u);
        EXPECT_EQ(enters[0].clientSessionId, loser);
    }

    // 같은 동시 로그인에서 끊기 지시는 진 쪽의 DB 레인에서 바로 나가고, 이긴 쪽의 존 배정(LoginSuccess -> CompleteLogin)은 BASIC 에 줄 서 있다.
    // Gateway 가 그 지시로 닫아 접속 종료가 존 배정보다 먼저 BASIC 에 닿아도(여기선 BASIC 을 막아 그 순서를 만든다) 존에는 입장 다음 퇴장이 가고
    // (같은 playerId 레인, LockZoneEntry), 퇴장 완료 뒤 진 쪽이 들어간다.
    TEST_F(WorldFlowTest, SimultaneousLoginsWinnerCutBeforeItsZoneEntryLeavesInOrder)
    {
        constexpr Core::SessionId kFirst = 38;
        constexpr Core::SessionId kSecond = 39;
        const PlayerId playerId{1038};
        ClientConnects(kFirst);
        ClientConnects(kSecond);
        ASSERT_NO_FATAL_FAILURE(Pump());
        (void)TakeZoneStream(_zone1);
        const auto base = DbRequests().size();
        GatewaySendsFor(kFirst, Common::C2WLogin{.playerName = "ka_twin_held", .password = std::string(kPassword)});
        GatewaySendsFor(kSecond, Common::C2WLogin{.playerName = "ka_twin_held", .password = std::string(kPassword)});
        ASSERT_NO_FATAL_FAILURE(Pump());
        ASSERT_NO_FATAL_FAILURE(CompleteDb(base, SelectResult(playerId, "ka_twin_held")));
        ASSERT_NO_FATAL_FAILURE(CompleteDb(base + 1, SelectResult(playerId, "ka_twin_held")));
        ASSERT_EQ(DbRequests().size(), base + 4);
        (void)TakeGatewayAll();

        {
            const auto hold = HoldBasic();
            ASSERT_NO_FATAL_FAILURE(CompleteDbWhileBasicIsHeld(base + 2, LoadResult()));   // kFirst 인증 확정, LoginSuccess 는 막힌 뒤에
            ASSERT_NO_FATAL_FAILURE(CompleteDbWhileBasicIsHeld(base + 3, LoadResult()));   // kSecond 가 kFirst 를 보고 끊기 + 306
            EXPECT_EQ(TakeGatewayDisconnects(), std::vector<uint64_t>{kFirst}) << "끊기 지시는 DB 레인에서 바로 나간다";
            ClientDisconnects(kFirst);   // Gateway 가 그 지시로 닫았다 -- 존 배정보다 먼저 줄 선다
        }
        ASSERT_NO_FATAL_FAILURE(Pump());

        const auto zoneFrames = TakeZoneStream(_zone1);
        ASSERT_EQ(zoneFrames.size(), 2u);
        EXPECT_EQ(zoneFrames[0].innerPacketId, PacketId::W2ZEnterZone);
        EXPECT_EQ(zoneFrames[1].innerPacketId, PacketId::W2ZLeaveZone) << "입장 다음 퇴장(퇴장이 입장을 앞지르지 않는다)";
        EXPECT_EQ(zoneFrames[1].clientSessionId, kFirst);
        ASSERT_NE(Player(kFirst), nullptr);
        EXPECT_TRUE(Player(kFirst)->IsLeaving());

        ZoneSendsFor(_zone1, playerId, kFirst, Common::Z2WLeaveZoneDone{.zoneId = ZoneId{1}});
        ASSERT_NO_FATAL_FAILURE(Pump());
        EXPECT_EQ(Player(kFirst), nullptr);
        EXPECT_EQ(Population(ZoneId{1}), 0);

        ASSERT_NO_FATAL_FAILURE(LoginUntilLoad(kSecond, playerId, "ka_twin_held"));
        size_t load = 0;
        ASSERT_NO_FATAL_FAILURE(LastDbRequestCalling("dbo.usp_players_load", load));
        ASSERT_NO_FATAL_FAILURE(CompleteDb(load, LoadResult()));
        EXPECT_EQ(_playerManager->Get(playerId)->clientSessionId, kSecond);
        EXPECT_EQ(Population(ZoneId{1}), 1);
        EXPECT_TRUE(TakeGatewayDisconnects().empty());
    }

    // 옛 접속이 인증은 됐지만 존이 없던 경우(LoginNoZoneAvailable -- 존 키 0). 새 로그인이 끊기를 지시하고 306, Gateway 가 닫으면
    // 기다릴 존이 없어 바로 표에서 빠지고(두 단계 퇴장 없음), 다시 보내면 들어간다.
    TEST_F(WorldFlowTest, SameAccountLoginCutsAnAuthenticatedConnectionWithoutAZone)
    {
        constexpr Core::SessionId kOld = 40;
        constexpr Core::SessionId kNew = 41;
        const PlayerId playerId{1040};
        ZoneLinkCloses(_zone1);
        ZoneLinkCloses(_zone2);
        ASSERT_NO_FATAL_FAILURE(Pump());
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kOld, playerId, "ka_nozone"));
        auto sent = TakeGatewayAll();
        ASSERT_EQ(LoginResults(sent.relays, kOld).size(), 1u);
        ASSERT_EQ(LoginResults(sent.relays, kOld)[0].errorCode, EErrorCode::LoginNoZoneAvailable) << "인증은 됐고 존이 없다";
        ASSERT_TRUE(Player(kOld)->IsAuthenticated());

        // 존이 다시 붙는다(옛 접속은 존 없이 남아 있다).
        RegisterZone(_zone1, ZoneId{1}, 0.0f);
        ASSERT_NO_FATAL_FAILURE(Pump());

        ClientConnects(kNew);
        ASSERT_NO_FATAL_FAILURE(Pump());
        ASSERT_NO_FATAL_FAILURE(LoginUntilLoad(kNew, playerId, "ka_nozone"));
        sent = TakeGatewayAll();
        EXPECT_EQ(sent.disconnects, std::vector<uint64_t>{kOld}) << "존이 없는 옛 접속도 끊는다";
        ASSERT_EQ(LoginResults(sent.relays, kNew).size(), 1u);
        EXPECT_EQ(LoginResults(sent.relays, kNew)[0].errorCode, EErrorCode::LoginPreviousSessionClosing);

        ClientDisconnects(kOld);
        ASSERT_NO_FATAL_FAILURE(Pump());
        EXPECT_EQ(Player(kOld), nullptr) << "기다릴 존이 없어 바로 빠진다";
        EXPECT_TRUE(Only(TakeZoneStream(_zone1), PacketId::W2ZLeaveZone).empty()) << "존에 퇴장을 보내지 않는다";
        EXPECT_EQ(_playerManager->Get(playerId), nullptr);

        ASSERT_NO_FATAL_FAILURE(LoginUntilLoad(kNew, playerId, "ka_nozone"));
        size_t load = 0;
        ASSERT_NO_FATAL_FAILURE(LastDbRequestCalling("dbo.usp_players_load", load));
        ASSERT_NO_FATAL_FAILURE(CompleteDb(load, LoadResult()));
        EXPECT_EQ(_playerManager->Get(playerId)->clientSessionId, kNew);
        EXPECT_EQ(Population(ZoneId{1}), 1);
        const auto enters = Only(TakeZoneStream(_zone1), PacketId::W2ZEnterZone);
        ASSERT_EQ(enters.size(), 1u);
        EXPECT_EQ(enters[0].clientSessionId, kNew);
    }

    // ── 하한값에서 ping 하나가 빠지고 다음 것이 늦을 때(2차 리뷰 C1-03) ───────────
    // 설정 검사가 받는 가장 작은 keepalive.timeout_ms(kMinKeepAliveTimeout)로 돈다. 존 안 ping 은 주기 이상 간격으로만 나가므로(PingTimer.Due)
    // 하나가 빠지면 다음 수신은 주기 x 2 에 프레임·봇 틱만큼 더 늦다. 하한은 그 경우를 끊지 않아야 한다.
    // 예전 하한(주기 x 2 = 10초)은 판정이 '>=' 라 주기 x 2 가 되는 순간 끊었다.
    class WorldFlowKeepAliveMinimumTest : public WorldFlowTest
    {
    protected:
        [[nodiscard]] KeepAliveSettings KeepAlive() const override { return KeepAliveSettings{.timeout = kMinKeepAliveTimeout}; }
    };

    TEST_F(WorldFlowKeepAliveMinimumTest, OneMissedZonePingFollowedByALateOneIsNotCut)
    {
        constexpr Core::SessionId kClient = 35;
        constexpr std::chrono::milliseconds kZonePing{Common::kZonePingIntervalMs};
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kClient, PlayerId{1035}, "ka_minimum"));
        GatewaySendsFor(kClient, Common::C2WPing{});
        ASSERT_NO_FATAL_FAILURE(Pump());
        (void)TakeGatewayDisconnects();

        AdvanceClock(2 * kZonePing + 500ms);   // 다음 ping 하나가 빠지고, 그다음 것이 0.5초 늦다
        ASSERT_NO_FATAL_FAILURE(RunKeepAliveCheck());
        EXPECT_TRUE(TakeGatewayDisconnects().empty()) << "하한값에서 ping 하나 빠지고 조금 늦었다고 끊으면 안 된다";

        GatewaySendsFor(kClient, Common::C2WPing{});
        ASSERT_NO_FATAL_FAILURE(Pump());
        AdvanceClock(kMinKeepAliveTimeout);
        ASSERT_NO_FATAL_FAILURE(RunKeepAliveCheck());
        EXPECT_EQ(TakeGatewayDisconnects(), std::vector<uint64_t>{kClient}) << "하한값만큼 조용하면 끊는다";
    }
}
