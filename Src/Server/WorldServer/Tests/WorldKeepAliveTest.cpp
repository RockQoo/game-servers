#include "WorldFlowHarness.h"

// 무패킷 시간 초과(KeepAlive): 로그인 뒤 클라이언트 패킷이 keepalive.timeout_ms(기본 13초) 동안 없으면 World 가 Gateway 에
// 끊기(W2GDisconnectClient)를 지시한다. 시계는 받침의 가짜 시계(AdvanceClock), 검사 만기는 RunKeepAliveCheck 가 TIMER 레인에 넣는다.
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

    // 로그인 전 연결(접속만, 로그인 DB 왕복 중)은 World 검사 대상이 아니다 -- 그쪽은 Gateway 의 접속 직후 시간 초과가 맡는다.
    TEST_F(WorldFlowTest, ClientsBeforeLoginAreNotCheckedByWorld)
    {
        constexpr Core::SessionId kConnectedOnly = 14;
        constexpr Core::SessionId kLoggingIn = 15;
        ClientConnects(kConnectedOnly);
        ClientConnects(kLoggingIn);
        ASSERT_NO_FATAL_FAILURE(Pump());
        ASSERT_NO_FATAL_FAILURE(LoginUntilLoad(kLoggingIn, PlayerId{1005}, "ka_loading"));   // 콘텐츠 적재가 보류된 채
        (void)TakeGatewayDisconnects();

        AdvanceClock(kTimeout * 10);
        ASSERT_NO_FATAL_FAILURE(RunKeepAliveCheck());
        EXPECT_TRUE(TakeGatewayDisconnects().empty());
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
}
