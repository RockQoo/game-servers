#include "WorldFlowHarness.h"

// 오프라인 모드(시작 요청 검사, 일회용 토큰 로그인, 같은 계정 규칙과 306 재시도, BotServer 링크 해제)와 개발 봇 표시.
// 받침은 WorldFlowHarness.h. 존 1 = x [0, 100), 존 2 = x [100, 200), y [0, 100).
namespace
{
    using namespace WorldFlow;

    constexpr Core::SessionId kUser = 21;
    constexpr Core::SessionId kBot = 22;
    constexpr Core::SessionId kBotRetry = 23;
    constexpr PlayerId kPlayer{4'100'000'000'000'000'201};
    constexpr PlayerId kOther{4'100'000'000'000'000'202};
    constexpr Common::SkillId kSlash{1};

    [[nodiscard]] Common::C2WOfflineStart PathOf(std::vector<Common::Position> points, const Common::SkillId skill = kSlash)
    {
        return Common::C2WOfflineStart{.waypoints = std::move(points), .attackSkill = skill};
    }

    [[nodiscard]] std::vector<EErrorCode> StartResults(const std::vector<GatewayFrame>& frames, const Core::SessionId clientSessionId)
    {
        std::vector<EErrorCode> results;
        for (const auto& frame : frames)
        {
            if (frame.clientSessionId == clientSessionId && frame.innerPacketId == PacketId::W2COfflineStart)
            {
                Common::W2COfflineStart packet{};
                EXPECT_TRUE(Common::FromBytes(packet, frame.innerPayload));
                results.push_back(packet.errorCode);
            }
        }
        return results;
    }

    class WorldOfflineTest : public WorldFlowTest
    {
    protected:
        // 존 안의 유저가 시작을 보내고 결과 하나를 받는다.
        [[nodiscard]] EErrorCode SendStart(const Core::SessionId clientSessionId, const Common::C2WOfflineStart& packet)
        {
            GatewaySendsFor(clientSessionId, packet);
            Pump();
            const auto results = StartResults(TakeGateway(), clientSessionId);
            EXPECT_EQ(results.size(), 1u);
            return results.empty() ? EErrorCode::RequestAborted : results.front();
        }

        // 유저가 들어와 시작까지 마친다. BotServer 가 받은 시작 지시를 돌려준다.
        void UserStartsOffline(Common::W2BOfflineStart& start)
        {
            BotLinkOpens();
            ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kUser, kPlayer, "offline_user"));
            (void)TakeGateway();
            (void)TakeZoneStream(_zone1);
            ASSERT_EQ(SendStart(kUser, PathOf({{10.0f, 10.0f}, {150.0f, 50.0f}})), EErrorCode::Success);
            const auto starts = TakeBotStarts();
            ASSERT_EQ(starts.size(), 1u);
            start = starts.front();
        }

        // 유저 접속이 끝나고 존이 퇴장 완료를 돌려준다(캐시가 지워진다).
        void UserLeaves()
        {
            ClientDisconnects(kUser);
            ASSERT_NO_FATAL_FAILURE(Pump());
            ZoneSendsFor(_zone1, kPlayer, kUser, Common::Z2WLeaveZoneDone{.zoneId = ZoneId{1}});
            ASSERT_NO_FATAL_FAILURE(Pump());
            ASSERT_EQ(Player(kUser), nullptr);
        }

        // 봇이 Gateway 에 붙어 토큰 로그인을 보낸다(적재 요청이 있으면 그 번호).
        void BotSendsLogin(const Core::SessionId botSession, const PlayerId playerId, const Common::BotToken& token,
                           const bool connect = true)
        {
            if (connect)
            {
                ClientConnects(botSession);
            }
            GatewaySendsFor(botSession, Common::C2WOfflineLogin{.playerId = playerId.Value(), .token = token});
            ASSERT_NO_FATAL_FAILURE(Pump());
        }

        void CompleteLastLoad()
        {
            size_t load = 0;
            ASSERT_NO_FATAL_FAILURE(LastDbRequestCalling("dbo.usp_players_load", load));
            ASSERT_NO_FATAL_FAILURE(CompleteDb(load, LoadResult()));
        }

        [[nodiscard]] size_t LoadRequests() const
        {
            const auto requests = DbRequests();
            return static_cast<size_t>(std::ranges::count_if(requests, [](const auto& request) { return request.Calls("dbo.usp_players_load"); }));
        }
    };

    // ── 시작 요청 검사 ───────────────────────────────────────────────────────────

    TEST_F(WorldOfflineTest, StartIsRefusedWhenNotInZone)
    {
        BotLinkOpens();
        ClientConnects(kUser);
        ASSERT_NO_FATAL_FAILURE(Pump());
        EXPECT_EQ(SendStart(kUser, PathOf({{10.0f, 10.0f}})), EErrorCode::OfflineNotInZone) << "로그인 전";
        EXPECT_TRUE(TakeBotStarts().empty());
    }

    TEST_F(WorldOfflineTest, StartIsRefusedWithoutBotServer)
    {
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kUser, kPlayer, "offline_nobot"));
        (void)TakeGateway();
        EXPECT_EQ(SendStart(kUser, PathOf({{10.0f, 10.0f}})), EErrorCode::OfflineBotServerDown);
    }

    TEST_F(WorldOfflineTest, StartIsRefusedForABadPathOrSkill)
    {
        BotLinkOpens();
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kUser, kPlayer, "offline_badpath"));
        (void)TakeGateway();

        EXPECT_EQ(SendStart(kUser, PathOf({})), EErrorCode::OfflineInvalidPath) << "지점 0개";
        std::vector<Common::Position> tooMany(Common::C2WOfflineStart::kMaxWaypoints + 1, Common::Position{10.0f, 10.0f});
        EXPECT_EQ(SendStart(kUser, PathOf(tooMany)), EErrorCode::OfflineInvalidPath) << "상한 + 1";
        EXPECT_EQ(SendStart(kUser, PathOf({{std::numeric_limits<float>::quiet_NaN(), 10.0f}})), EErrorCode::OfflineInvalidPath);
        EXPECT_EQ(SendStart(kUser, PathOf({{10.0f, 10.0f}, {500.0f, 10.0f}})), EErrorCode::OfflineInvalidPath) << "어느 존에도 없음";
        EXPECT_EQ(SendStart(kUser, PathOf({{10.0f, 10.0f}}, Common::SkillId{})), EErrorCode::OfflineInvalidSkill);
        EXPECT_TRUE(TakeBotStarts().empty()) << "거절이면 BotServer 에 아무것도 안 간다";
        EXPECT_EQ(_botRegistry.TicketCount(), 0u);
    }

    // 토큰을 쓰기 전에 다시 보내면 BotServer 에 시작이 또 가지 않는다(한 사람이 BotServer 자리를 채우지 못하게).
    // 서버 봇의 공격 기술을 클라이언트가 정한다: 그 직업에 없는 기술이면 Zone 이 공격마다 거절해 봇이 몬스터 앞에 멈춘다.
    TEST_F(WorldOfflineTest, StartIsRefusedForASkillOutsideTheClass)
    {
        BotLinkOpens();
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kUser, kPlayer, "offline_skill"));
        (void)TakeGateway();
        EXPECT_EQ(SendStart(kUser, PathOf({{10.0f, 10.0f}}, Common::SkillId{4})), EErrorCode::OfflineInvalidSkill) << "마법사 기술";
        EXPECT_EQ(SendStart(kUser, PathOf({{10.0f, 10.0f}}, Common::SkillId{99})), EErrorCode::OfflineInvalidSkill) << "없는 기술";
        EXPECT_TRUE(TakeBotStarts().empty());
        EXPECT_EQ(SendStart(kUser, PathOf({{10.0f, 10.0f}}, Common::SkillId{2})), EErrorCode::Success) << "기사의 두 번째 기술";
    }

    TEST_F(WorldOfflineTest, SecondStartWhileTheTokenIsUnusedIsRefused)
    {
        Common::W2BOfflineStart start{};
        ASSERT_NO_FATAL_FAILURE(UserStartsOffline(start));
        for (int repeat = 0; repeat < 3; ++repeat)
        {
            EXPECT_EQ(SendStart(kUser, PathOf({{10.0f, 10.0f}})), EErrorCode::OfflineAlreadyStarted);
        }
        EXPECT_TRUE(TakeBotStarts().empty());
        EXPECT_EQ(_botRegistry.TicketCount(), 1u);

        // 토큰 유효 시간이 지나면 다시 걸 수 있다(봇이 못 들어온 경우).
        AdvanceClock(std::chrono::milliseconds{30000});
        EXPECT_EQ(SendStart(kUser, PathOf({{10.0f, 10.0f}})), EErrorCode::Success);
        EXPECT_EQ(TakeBotStarts().size(), 1u);
    }

    TEST_F(WorldOfflineTest, StartIsRefusedWhileLeaving)
    {
        BotLinkOpens();
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kUser, kPlayer, "offline_leaving"));
        (void)TakeGateway();
        // 같은 레인에 끊김이 먼저 줄 선다.
        ClientDisconnects(kUser);
        GatewaySendsFor(kUser, PathOf({{10.0f, 10.0f}}));
        ASSERT_NO_FATAL_FAILURE(Pump());
        EXPECT_EQ(StartResults(TakeGateway(), kUser), std::vector{EErrorCode::OfflineNotInZone});
    }

    TEST_F(WorldOfflineTest, AcceptedStartSendsTheTicketOnlyToBotServer)
    {
        Common::W2BOfflineStart start{};
        ASSERT_NO_FATAL_FAILURE(UserStartsOffline(start));
        EXPECT_EQ(start.playerId, kPlayer.Value());
        EXPECT_EQ(start.playerName, "offline_user");
        EXPECT_EQ(start.characterClass, Common::kDefaultClass);
        EXPECT_EQ(start.attackSkill, kSlash);
        ASSERT_EQ(start.waypoints.size(), 2u);
        EXPECT_FLOAT_EQ(start.waypoints[1].x, 150.0f);
        EXPECT_TRUE(start.token.high != 0 || start.token.low != 0);
        EXPECT_EQ(_botRegistry.TicketCount(), 1u);
    }

    // ── 토큰 로그인 ──────────────────────────────────────────────────────────────

    TEST_F(WorldOfflineTest, BotLoginAfterTheUserLeftEntersMarkedOffline)
    {
        Common::W2BOfflineStart start{};
        ASSERT_NO_FATAL_FAILURE(UserStartsOffline(start));
        ASSERT_NO_FATAL_FAILURE(UserLeaves());
        (void)TakeZoneStream(_zone1);

        const auto selects = [this] {
            return std::ranges::count_if(DbRequests(), [](const auto& request) { return request.Calls("dbo.usp_players_select"); });
        };
        const auto selectsBefore = selects();
        ASSERT_NO_FATAL_FAILURE(BotSendsLogin(kBot, kPlayer, start.token));
        EXPECT_EQ(selects(), selectsBefore) << "비밀번호 조회 없이 적재로 간다";
        ASSERT_NO_FATAL_FAILURE(CompleteLastLoad());

        const auto results = LoginResults(TakeGateway(), kBot);
        ASSERT_EQ(results.size(), 1u);
        EXPECT_EQ(results[0].errorCode, EErrorCode::Success);
        EXPECT_EQ(results[0].playerName, "offline_user");
        const auto enters = Only(TakeZoneStream(_zone1), PacketId::W2ZEnterZone);
        ASSERT_EQ(enters.size(), 1u);
        EXPECT_EQ(enters[0].As<Common::W2ZEnterZone>().botKind, Common::EBotKind::Offline) << "오프라인 표시가 입장 패킷에 실린다";
        EXPECT_EQ(_botRegistry.TicketCount(), 0u) << "쓴 토큰은 지운다";

        // 봇은 다시 오프라인을 걸 수 없다.
        EXPECT_EQ(SendStart(kBot, PathOf({{10.0f, 10.0f}})), EErrorCode::OfflineAlreadyBot);
    }

    TEST_F(WorldOfflineTest, TokenIsSingleUse)
    {
        Common::W2BOfflineStart start{};
        ASSERT_NO_FATAL_FAILURE(UserStartsOffline(start));
        ASSERT_NO_FATAL_FAILURE(UserLeaves());
        ASSERT_NO_FATAL_FAILURE(BotSendsLogin(kBot, kPlayer, start.token));
        ASSERT_NO_FATAL_FAILURE(CompleteLastLoad());
        (void)TakeGateway();
        const auto loads = LoadRequests();

        ASSERT_NO_FATAL_FAILURE(BotSendsLogin(kBotRetry, kPlayer, start.token));
        const auto results = LoginResults(TakeGateway(), kBotRetry);
        ASSERT_EQ(results.size(), 1u);
        EXPECT_EQ(results[0].errorCode, EErrorCode::LoginOfflineTokenInvalid);
        EXPECT_EQ(LoadRequests(), loads) << "두 번째 시도는 DB 에 가지 않는다";
    }

    TEST_F(WorldOfflineTest, WrongTokenOtherPlayerAndExpiredTokenAreRefused)
    {
        Common::W2BOfflineStart start{};
        ASSERT_NO_FATAL_FAILURE(UserStartsOffline(start));
        ASSERT_NO_FATAL_FAILURE(UserLeaves());
        const auto loads = LoadRequests();

        auto wrong = start.token;
        wrong.low ^= 1;
        ASSERT_NO_FATAL_FAILURE(BotSendsLogin(kBot, kPlayer, wrong));
        ASSERT_NO_FATAL_FAILURE(BotSendsLogin(kBot, kOther, start.token, false));
        ASSERT_NO_FATAL_FAILURE(BotSendsLogin(kBot, PlayerId{}, start.token, false));
        AdvanceClock(std::chrono::milliseconds{30000});
        ASSERT_NO_FATAL_FAILURE(BotSendsLogin(kBot, kPlayer, start.token, false));

        const auto results = LoginResults(TakeGateway(), kBot);
        ASSERT_EQ(results.size(), 4u);
        for (const auto& result : results)
        {
            EXPECT_EQ(result.errorCode, EErrorCode::LoginOfflineTokenInvalid);
        }
        EXPECT_EQ(LoadRequests(), loads);
        EXPECT_EQ(Player(kBot)->IsAuthenticated(), false);
    }

    // 유저가 아직 안 끊었으면 같은 계정 규칙(306)이 유저 접속을 끊고, 봇은 다시 보내 들어온다(토큰은 그때까지 남는다).
    TEST_F(WorldOfflineTest, BotRetriesAfter306WhileTheUserConnectionIsStillThere)
    {
        Common::W2BOfflineStart start{};
        ASSERT_NO_FATAL_FAILURE(UserStartsOffline(start));

        ASSERT_NO_FATAL_FAILURE(BotSendsLogin(kBot, kPlayer, start.token));
        const auto first = TakeGatewayAll();
        const auto results = LoginResults(first.relays, kBot);
        ASSERT_EQ(results.size(), 1u);
        EXPECT_EQ(results[0].errorCode, EErrorCode::LoginPreviousSessionClosing);
        EXPECT_EQ(first.disconnects, std::vector<uint64_t>{kUser}) << "남은 유저 접속에 끊기 지시";
        EXPECT_EQ(_botRegistry.TicketCount(), 1u) << "306 은 토큰을 쓰지 않는다";

        ASSERT_NO_FATAL_FAILURE(UserLeaves());
        (void)TakeZoneStream(_zone1);

        ASSERT_NO_FATAL_FAILURE(BotSendsLogin(kBot, kPlayer, start.token, false));
        ASSERT_NO_FATAL_FAILURE(CompleteLastLoad());
        const auto retry = LoginResults(TakeGateway(), kBot);
        ASSERT_EQ(retry.size(), 1u);
        EXPECT_EQ(retry[0].errorCode, EErrorCode::Success);
        const auto enters = Only(TakeZoneStream(_zone1), PacketId::W2ZEnterZone);
        ASSERT_EQ(enters.size(), 1u);
        EXPECT_EQ(enters[0].As<Common::W2ZEnterZone>().botKind, Common::EBotKind::Offline);
    }

    // 유저가 다시 로그인하면 같은 계정 규칙이 봇 접속을 끊는다(유저는 306 뒤 재시도로 들어간다).
    TEST_F(WorldOfflineTest, UserLoginAgainCutsTheBot)
    {
        Common::W2BOfflineStart start{};
        ASSERT_NO_FATAL_FAILURE(UserStartsOffline(start));
        ASSERT_NO_FATAL_FAILURE(UserLeaves());
        ASSERT_NO_FATAL_FAILURE(BotSendsLogin(kBot, kPlayer, start.token));
        ASSERT_NO_FATAL_FAILURE(CompleteLastLoad());
        (void)TakeGatewayAll();

        ClientConnects(kBotRetry);
        ASSERT_NO_FATAL_FAILURE(Pump());
        ASSERT_NO_FATAL_FAILURE(LoginUntilLoad(kBotRetry, kPlayer, "offline_user"));
        const auto take = TakeGatewayAll();
        EXPECT_EQ(take.disconnects, std::vector<uint64_t>{kBot});
        const auto results = LoginResults(take.relays, kBotRetry);
        ASSERT_EQ(results.size(), 1u);
        EXPECT_EQ(results[0].errorCode, EErrorCode::LoginPreviousSessionClosing);
    }

    // 링크 닫힘은 그 링크 레인에서 처리되므로, 유저 레인이 시작을 처리할 때 링크가 이미 닫혔을 수 있다.
    // 성공을 받은 클라이언트는 접속을 닫으므로, 보내지 못했으면 성공이라 답하지 않아야 한다.
    TEST_F(WorldOfflineTest, StartIsRefusedWhenTheLinkClosedBeforeTheSendAndLeavesNoToken)
    {
        BotLinkOpens();
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kUser, kPlayer, "offline_user"));
        (void)TakeGateway();
        _botLink->Close();   // 닫힘 통지(OnBotLinkClosed)는 아직 돌지 않았다

        EXPECT_EQ(SendStart(kUser, PathOf({{10.0f, 10.0f}})), EErrorCode::OfflineBotServerDown);
        EXPECT_EQ(_botRegistry.TicketCount(), 0u) << "보내지 못한 토큰은 남기지 않는다";
    }

    // 봇이 토큰을 쓰기 전에 유저가 마음을 바꿔 먼저 들어오면, 늦게 온 봇이 유저를 밀어내지 않아야 한다.
    TEST_F(WorldOfflineTest, UserLoginBeforeTheBotCancelsTheUnusedToken)
    {
        Common::W2BOfflineStart start{};
        ASSERT_NO_FATAL_FAILURE(UserStartsOffline(start));
        ASSERT_NO_FATAL_FAILURE(UserLeaves());
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kBotRetry, kPlayer, "offline_user"));
        (void)TakeGatewayAll();
        EXPECT_EQ(_botRegistry.TicketCount(), 0u) << "토큰 없는 로그인이 인증을 확정하면 그 사람의 토큰을 지운다";

        ASSERT_NO_FATAL_FAILURE(BotSendsLogin(kBot, kPlayer, start.token));
        const auto take = TakeGatewayAll();
        EXPECT_TRUE(take.disconnects.empty()) << "들어온 유저에게 끊기 지시가 가지 않는다";
        const auto results = LoginResults(take.relays, kBot);
        ASSERT_EQ(results.size(), 1u);
        EXPECT_EQ(results[0].errorCode, EErrorCode::LoginOfflineTokenInvalid);
    }

    // 유저의 적재와 봇의 적재가 같은 playerId DB 레인에 유저가 먼저 줄 섰다. 유저가 인증을 마치며 토큰을 지운 뒤
    // 봇의 적재가 끝나면, 봇은 같은 계정 규칙(앞 접속 끊기)보다 토큰을 먼저 보고 유저를 건드리지 않고 끝나야 한다.
    TEST_F(WorldOfflineTest, BotLoadQueuedBehindTheUsersLoginDoesNotCutTheUser)
    {
        Common::W2BOfflineStart start{};
        ASSERT_NO_FATAL_FAILURE(UserStartsOffline(start));
        ASSERT_NO_FATAL_FAILURE(UserLeaves());
        ClientConnects(kBotRetry);
        ASSERT_NO_FATAL_FAILURE(Pump());
        ASSERT_NO_FATAL_FAILURE(LoginUntilLoad(kBotRetry, kPlayer, "offline_user"));
        size_t userLoad = 0;
        ASSERT_NO_FATAL_FAILURE(LastDbRequestCalling("dbo.usp_players_load", userLoad));
        ASSERT_NO_FATAL_FAILURE(BotSendsLogin(kBot, kPlayer, start.token));
        size_t botLoad = 0;
        ASSERT_NO_FATAL_FAILURE(LastDbRequestCalling("dbo.usp_players_load", botLoad));
        ASSERT_NE(userLoad, botLoad) << "봇도 적재 전 검사를 지나 적재를 요청했다";
        (void)TakeGatewayAll();

        ASSERT_NO_FATAL_FAILURE(CompleteDb(userLoad, LoadResult()));
        ASSERT_NO_FATAL_FAILURE(CompleteDb(botLoad, LoadResult()));
        const auto take = TakeGatewayAll();
        EXPECT_TRUE(take.disconnects.empty()) << "먼저 들어온 유저에게 끊기 지시가 가지 않는다";
        const auto results = LoginResults(take.relays, kBot);
        ASSERT_EQ(results.size(), 1u);
        EXPECT_EQ(results[0].errorCode, EErrorCode::LoginOfflineTokenInvalid);
        EXPECT_NE(_playerManager->Get(kPlayer), nullptr);
    }

    // 로그인 전 접속은 누구나 토큰 로그인을 보낼 수 있다. 틀린 토큰을 끝없이 보내면 그만큼 레인 일과 Warning 이 생기므로 상한을 넘으면 끊는다.
    TEST_F(WorldOfflineTest, RepeatedWrongOfflineTokensOnOneConnectionGetItCut)
    {
        BotLinkOpens();
        ClientConnects(kBot);
        ASSERT_NO_FATAL_FAILURE(Pump());
        for (int i = 0; i < 10; ++i)
        {
            GatewaySendsFor(kBot, Common::C2WOfflineLogin{.playerId = kPlayer.Value(), .token = Common::BotToken{.high = 1, .low = 2}});
        }
        ASSERT_NO_FATAL_FAILURE(Pump());
        const auto take = TakeGatewayAll();
        EXPECT_EQ(take.disconnects, std::vector<uint64_t>{kBot}) << "끊기 지시는 한 번";
        EXPECT_EQ(LoginResults(take.relays, kBot).size(), LoginLimits{}.maxOfflineTokenFailures + 1)
            << "상한까지는 거절로 답하고, 넘은 시도에서 끊은 뒤로는 답하지 않는다";
    }

    TEST_F(WorldOfflineTest, BotLinkClosingDropsPendingTickets)
    {
        Common::W2BOfflineStart start{};
        ASSERT_NO_FATAL_FAILURE(UserStartsOffline(start));
        ASSERT_NO_FATAL_FAILURE(UserLeaves());

        BotLinkCloses();
        ASSERT_NO_FATAL_FAILURE(Pump());
        EXPECT_EQ(_botRegistry.TicketCount(), 0u);

        ASSERT_NO_FATAL_FAILURE(BotSendsLogin(kBot, kPlayer, start.token));
        const auto results = LoginResults(TakeGateway(), kBot);
        ASSERT_EQ(results.size(), 1u);
        EXPECT_EQ(results[0].errorCode, EErrorCode::LoginOfflineTokenInvalid);
    }

    // 발급과 보내기 사이에 링크가 바뀌면(옛 링크 닫힘 → 새 링크 열림) 새 링크가 토큰을 지운다. 발급한 링크가 아닌 새 링크로 보내면
    // 보내기는 성공해 유저는 0 을 받고 접속을 닫지만, 봇은 지워진 토큰으로 들어와 308 을 받는다.
    TEST(BotRegistryLinkTest, ATicketGoesOnlyToTheLinkItWasIssuedOn)
    {
        TestSupport::SessionTap tap;
        BotRegistry registry{std::chrono::milliseconds{30000}};
        const auto now = BotRegistry::Clock::now();
        EXPECT_FALSE(registry.IssueTicketOnLink(kPlayer, "u", now).has_value()) << "링크가 없으면 토큰도 없다";

        const auto oldLink = tap.Make();
        const auto newLink = tap.Make();
        ASSERT_TRUE(registry.TryTakeLink(oldLink));
        const auto issued = registry.IssueTicketOnLink(kPlayer, "u", now);
        ASSERT_TRUE(issued.has_value());
        EXPECT_EQ(issued->link, oldLink);

        oldLink->Close();
        registry.ClearLink(oldLink->Id());
        ASSERT_TRUE(registry.TryTakeLink(newLink));
        EXPECT_FALSE(registry.PeekTicket(kPlayer, issued->token, now).has_value()) << "새 링크가 앞 링크 몫 토큰을 지웠다";
        EXPECT_FALSE(Common::SendPacket(issued->link, Common::W2BOfflineStart{})) << "발급한 링크는 닫혀 보내지 못한다(그래서 701)";
    }

    // 토큰은 OS 난수에서 바로 128비트를 받는다. 예전처럼 random_device 한 번(32비트)을 씨앗으로 mt19937_64 를 돌리면
    // 프로세스의 토큰 수열 전체가 씨앗 2^32 개 중 하나로 정해진다(아래 두 줄이 그 사실).
    TEST(BotRegistryTokenTest, A32BitSeedDecidesTheWholeMersenneTwisterSequence)
    {
        static_assert(sizeof(std::random_device::result_type) == 4);
        std::mt19937_64 first{12345u};
        std::mt19937_64 second{12345u};
        EXPECT_EQ(first(), second());
        EXPECT_EQ(first(), second());
    }

    // 이름 바이트 상한(설정은 4096 까지)을 올려도 글자 수 상한(32)이 먼저 걸려, BotServer 로 가는 이름은 96바이트를 넘지 않는다.
    class WorldOfflineLongNameTest : public WorldOfflineTest
    {
    protected:
        [[nodiscard]] LoginLimits Login() const override { return LoginLimits{.maxNameBytes = 200}; }
    };

    TEST_F(WorldOfflineLongNameTest, NamesLongerThanTheBotLinkLimitNeverLogIn)
    {
        const std::string kGa{static_cast<char>(0xEA), static_cast<char>(0xB0), static_cast<char>(0x80)};   // 가(UTF-8 3바이트)
        std::string longest;
        for (int i = 0; i < 32; ++i)
        {
            longest += kGa;
        }
        ClientConnects(kBot);
        ASSERT_NO_FATAL_FAILURE(Pump());
        GatewaySendsFor(kBot, Common::C2WLogin{.playerName = longest + kGa, .password = "pw"});
        ASSERT_NO_FATAL_FAILURE(Pump());
        const auto refused = LoginResults(TakeGateway(), kBot);
        ASSERT_EQ(refused.size(), 1u);
        EXPECT_EQ(refused[0].errorCode, EErrorCode::LoginInvalidInput) << "33글자 99바이트";

        BotLinkOpens();
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kUser, kPlayer, longest));
        (void)TakeGateway();
        EXPECT_EQ(SendStart(kUser, PathOf({{10.0f, 10.0f}})), EErrorCode::Success);
        const auto starts = TakeBotStarts();   // BotServer 처럼 FromBytes 로 읽는다
        ASSERT_EQ(starts.size(), 1u);
        EXPECT_EQ(starts[0].playerName.size(), Common::W2BOfflineStart::kMaxPlayerNameBytes);
    }

    // ── 개발 봇 표시 ─────────────────────────────────────────────────────────────

    // 개발 봇 받침: BotServer 가 이름과 값을 알리고, 봇은 같은 접속으로 값을 보인 뒤 비밀번호로 로그인한다.
    class WorldDevBotTest : public WorldOfflineTest
    {
    protected:
        static constexpr Common::BotToken kSecret{.high = 0x1234, .low = 0x5678};

        // 로그인을 끝내고 존 1 입장 패킷의 봇 종류를 돌려준다.
        [[nodiscard]] Common::EBotKind LoginWith(const Core::SessionId clientSessionId, const PlayerId playerId,
                                                 const std::string& playerName, const std::optional<Common::BotToken>& proof)
        {
            ClientConnects(clientSessionId);
            if (proof)
            {
                GatewaySendsFor(clientSessionId, Common::C2WDevBotProof{.token = *proof});
            }
            Pump();
            LoginUntilLoad(clientSessionId, playerId, playerName);
            CompleteLastLoad();
            const auto enters = Only(TakeZoneStream(_zone1), PacketId::W2ZEnterZone);
            EXPECT_EQ(enters.size(), 1u);
            return enters.empty() ? Common::EBotKind::None : enters.back().As<Common::W2ZEnterZone>().botKind;
        }

        template <typename TPacket>
        void SendOn(const Core::Session::SPtr& link, const TPacket& packet)
        {
            const auto payload = Common::ToBytes(packet);
            _botHandler.OnPacket(link, Core::PacketHeader{.bodySize = static_cast<uint32_t>(payload.size()),
                                                         .id = std::to_underlying(TPacket::kPacketId)}, payload);
        }
    };

    TEST_F(WorldDevBotTest, OnlyTheConnectionThatShowsTheAnnouncedValueIsMarkedDev)
    {
        BotLinkOpens();
        BotSends(Common::B2WDevBotRegister{.playerName = "bot_1", .token = kSecret});
        ASSERT_NO_FATAL_FAILURE(Pump());

        EXPECT_EQ(LoginWith(kBot, kPlayer, "bot_1", kSecret), Common::EBotKind::Dev);
        EXPECT_EQ(LoginWith(kUser, kOther, "bot_2", kSecret), Common::EBotKind::None) << "알리지 않은 이름이면 값이 맞아도 사람이다";
    }

    // 사람이 개발 봇 계정 이름을 먼저 가입했거나 기본 비밀번호를 알아도, 값을 모르니 봇으로 보이지 않는다.
    TEST_F(WorldDevBotTest, AHumanLoggingIntoAnAnnouncedNameIsNotMarkedDev)
    {
        BotLinkOpens();
        BotSends(Common::B2WDevBotRegister{.playerName = "bot_1", .token = kSecret});
        ASSERT_NO_FATAL_FAILURE(Pump());

        EXPECT_EQ(LoginWith(kUser, kPlayer, "bot_1", std::nullopt), Common::EBotKind::None) << "값 없이";
    }

    TEST_F(WorldDevBotTest, AWrongValueOrAValueForAnotherNameIsNotMarkedDev)
    {
        BotLinkOpens();
        BotSends(Common::B2WDevBotRegister{.playerName = "bot_1", .token = kSecret});
        BotSends(Common::B2WDevBotRegister{.playerName = "bot_2", .token = Common::BotToken{.high = 9, .low = 9}});
        ASSERT_NO_FATAL_FAILURE(Pump());

        auto wrong = kSecret;
        wrong.low ^= 1;
        EXPECT_EQ(LoginWith(kUser, kPlayer, "bot_1", wrong), Common::EBotKind::None);
        EXPECT_EQ(LoginWith(kBot, kOther, "bot_2", kSecret), Common::EBotKind::None) << "bot_1 의 값으로 bot_2";
    }

    TEST_F(WorldDevBotTest, DevBotNamesAreForgottenWhenTheLinkCloses)
    {
        BotLinkOpens();
        BotSends(Common::B2WDevBotRegister{.playerName = "bot_1", .token = kSecret});
        BotLinkCloses();
        ASSERT_NO_FATAL_FAILURE(Pump());

        EXPECT_EQ(LoginWith(kBot, kPlayer, "bot_1", kSecret), Common::EBotKind::None);
    }

    // 9300 에 붙었다 바로 끊는 연결 하나가 살아 있는 BotServer 링크를 잊게 하면, BotServer 는 자기 링크가 살아 있어 다시 붙지 않는다.
    TEST_F(WorldDevBotTest, ASecondConnectionWhileTheLinkIsAliveIsClosedAndTheLinkStays)
    {
        BotLinkOpens();
        BotSends(Common::B2WDevBotRegister{.playerName = "bot_1", .token = kSecret});
        const auto intruder = _tap.Make();
        _botHandler.OnSessionOpened(intruder);
        SendOn(intruder, Common::B2WDevBotRegister{.playerName = "bot_2", .token = kSecret});
        ASSERT_NO_FATAL_FAILURE(Pump());
        EXPECT_TRUE(Core::SessionTestAccess::IsClosed(*intruder)) << "살아 있는 링크가 있으면 새 연결은 닫는다";
        _botHandler.OnClosed(intruder, std::error_code{});
        ASSERT_NO_FATAL_FAILURE(Pump());

        EXPECT_EQ(_botRegistry.GetLink(), _botLink) << "앞 링크를 지킨다";
        EXPECT_EQ(LoginWith(kBot, kPlayer, "bot_1", kSecret), Common::EBotKind::Dev) << "앞 링크가 알린 이름은 남는다";
        EXPECT_EQ(LoginWith(kUser, kOther, "bot_2", kSecret), Common::EBotKind::None) << "닫은 연결의 알림은 버린다";
        (void)TakeGateway();
        EXPECT_EQ(SendStart(kUser, PathOf({{10.0f, 10.0f}})), EErrorCode::Success) << "오프라인 시작이 701 이 되지 않는다";
    }

    // BotServer 는 이 답을 받은 뒤에 개발 봇을 붙인다. 같은 링크 레인에서 이름 뒤에 처리되므로 답이 나갈 때 이름은 이미 기억했다.
    TEST_F(WorldDevBotTest, RegisterDoneIsAnsweredAfterTheNamesOnlyOnTheLiveLink)
    {
        BotLinkOpens();
        const auto intruder = _tap.Make();
        _botHandler.OnSessionOpened(intruder);
        SendOn(intruder, Common::B2WDevBotRegisterDone{.count = 0});
        BotSends(Common::B2WDevBotRegister{.playerName = "bot_1", .token = kSecret});
        BotSends(Common::B2WDevBotRegisterDone{.count = 1});
        ASSERT_NO_FATAL_FAILURE(Pump());

        std::vector<uint32_t> answers;
        for (const auto& frame : _tap.Take(_botLink))
        {
            Common::W2BDevBotRegistered answer{};
            if (frame.packetId == PacketId::W2BDevBotRegistered && Common::FromBytes(answer, frame.payload))
            {
                answers.push_back(answer.count);
            }
        }
        EXPECT_EQ(answers, std::vector<uint32_t>{1});
        EXPECT_TRUE(std::ranges::none_of(_tap.Take(intruder), [](const auto& frame) { return frame.packetId == PacketId::W2BDevBotRegistered; }))
            << "닫는 연결에는 답하지 않는다";
        EXPECT_EQ(LoginWith(kBot, kPlayer, "bot_1", kSecret), Common::EBotKind::Dev);
        _botHandler.OnClosed(intruder, std::error_code{});
    }

    // 앞 링크가 정말 끊겼으면(평소 끊김) 다음 연결을 받는다. 닫힌 옛 링크의 늦은 알림은 새 링크 몫에 섞이지 않는다.
    TEST_F(WorldDevBotTest, AfterTheOldLinkClosesTheNextConnectionBecomesTheLink)
    {
        BotLinkOpens();
        BotLinkCloses();
        const auto newLink = _tap.Make();
        _botHandler.OnSessionOpened(newLink);
        SendOn(newLink, Common::B2WDevBotRegister{.playerName = "bot_1", .token = kSecret});
        BotSends(Common::B2WDevBotRegister{.playerName = "bot_2", .token = kSecret});   // 옛 링크의 늦은 알림
        ASSERT_NO_FATAL_FAILURE(Pump());

        EXPECT_FALSE(Core::SessionTestAccess::IsClosed(*newLink));
        EXPECT_EQ(_botRegistry.GetLink(), newLink);
        EXPECT_EQ(LoginWith(kBot, kPlayer, "bot_1", kSecret), Common::EBotKind::Dev) << "새 링크의 이름은 남는다";
        EXPECT_EQ(LoginWith(kUser, kOther, "bot_2", kSecret), Common::EBotKind::None) << "옛 링크의 알림은 버린다";
        _botHandler.OnClosed(newLink, std::error_code{});
    }
}
