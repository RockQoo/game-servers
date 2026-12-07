#include "WorldFlowHarness.h"

// 직업 선택 로그인(2026-12-06). 받침은 WorldFlowHarness.h(진짜 BASIC·DB 레인 + 가짜 DB).
//
//   없는 이름 + 직업 없음  -> 만들지 않고 LoginClassRequired(307). 같은 연결이 직업을 붙여 다시 보낼 수 있다
//   없는 이름 + 직업       -> usp_players_upsert 에 그 직업 -> 적재(④ 직업) -> 로그인 결과·입장 패킷에 직업
//   있는 이름              -> 요청의 직업은 무시하고 DB(적재 ④)의 직업으로 들어간다
//   모르는 직업 값         -> DB 에 가지 않고 LoginInvalidInput
//   존 이동·원래 존 복귀   -> 다시 보내는 입장 패킷에도 직업
//   같은 이름 동시 생성    -> 패자는 다시 조회: 같은 비밀번호면 승자가 만든 행(그 직업)으로, 다른 비밀번호면 LoginWrongPassword
namespace
{
    using namespace WorldFlow;
    using Common::ECharacterClass;

    constexpr Core::SessionId kClient = 21;
    constexpr Core::SessionId kRival = 22;
    constexpr PlayerId kNewPlayer{4'200'000'000'000'000'001};

    class ClassLoginFlowTest : public WorldFlowTest
    {
    protected:
        // 새 계정의 playerId 는 World 가 RUID 로 발급한다(LoginProcessor::CreatePlayer). 다른 흐름 TC 는 생성까지 가지 않는다.
        static void SetUpTestSuite()
        {
            if (!Core::Ruid::Initialized())
            {
                Core::Ruid::Init(1);
            }
        }

        void SendLogin(const std::string& playerName, const ECharacterClass characterClass,
                       const Core::SessionId clientSessionId = kClient, const std::string_view password = kPassword)
        {
            GatewaySendsFor(clientSessionId, Common::C2WLogin{.playerName = playerName, .password = std::string(password),
                                                              .characterClass = characterClass});
            ASSERT_NO_FATAL_FAILURE(Pump());
        }

        // 그 연결에 간 존 입장 패킷의 직업들.
        [[nodiscard]] static std::vector<ECharacterClass> EnteredClasses(const std::vector<ZoneStreamFrame>& frames,
                                                                         const Core::SessionId clientSessionId)
        {
            std::vector<ECharacterClass> classes;
            for (const auto& frame : Only(frames, PacketId::W2ZEnterZone))
            {
                if (frame.clientSessionId == clientSessionId)
                {
                    classes.push_back(frame.As<Common::W2ZEnterZone>().characterClass);
                }
            }
            return classes;
        }

        // 같은 이름을 두 연결이 다른 직업으로 동시에 만든다(리뷰 R2). 두 이름 조회 모두 0행 -> 둘 다 생성 -> 승자(kClient,
        // 기사)의 upsert 는 제안값, 패자(kRival, 마법사)의 upsert 는 승자의 playerId 를 돌려준다(SP 의 MERGE MATCHED).
        // 패자는 다시 조회해야 한다 -- 그 조회 요청 번호를 돌려준다(승자의 로그인은 끝까지 끝낸다).
        void RaceToCreate(const std::string& playerName, const std::string_view rivalPassword, size_t& rivalReselect,
                          PlayerId& winnerId)
        {
            ClientConnects(kClient);
            ClientConnects(kRival);
            ASSERT_NO_FATAL_FAILURE(Pump());
            ASSERT_NO_FATAL_FAILURE(SendLogin(playerName, ECharacterClass::Knight, kClient));
            ASSERT_NO_FATAL_FAILURE(SendLogin(playerName, ECharacterClass::Mage, kRival, rivalPassword));
            ASSERT_EQ(DbRequests().size(), 2u);
            ASSERT_TRUE(DbRequests()[0].Calls("dbo.usp_players_select") && DbRequests()[1].Calls("dbo.usp_players_select"));

            // DB 레인은 하나라 요청 번호 순서대로 끝낸다.
            ASSERT_NO_FATAL_FAILURE(CompleteDb(0, Core::DbResult{Core::DbResultSet{}}));
            ASSERT_NO_FATAL_FAILURE(CompleteDb(1, Core::DbResult{Core::DbResultSet{}}));
            const auto requests = DbRequests();
            ASSERT_EQ(requests.size(), 4u) << "둘 다 생성으로 갔다";
            ASSERT_TRUE(requests[2].Calls("dbo.usp_players_upsert") && requests[3].Calls("dbo.usp_players_upsert"));
            ASSERT_EQ(requests[2].ownerId, static_cast<int64_t>(kClient));
            ASSERT_EQ(std::get<uint8_t>(requests[3].commands.at(0).params[3]), std::to_underlying(ECharacterClass::Mage));

            winnerId = PlayerId{std::get<int64_t>(requests[2].commands.at(0).params[0])};
            ASSERT_NO_FATAL_FAILURE(CompleteDb(2, Core::DbResult{Core::DbResultSet{Core::DbRow{winnerId.Value()}}}));
            ASSERT_NO_FATAL_FAILURE(CompleteDb(3, Core::DbResult{Core::DbResultSet{Core::DbRow{winnerId.Value()}}}));

            // 승자: 적재(4). 패자: 자기 행이 아니라 조회부터 다시(5).
            const auto after = DbRequests();
            ASSERT_EQ(after.size(), 6u);
            ASSERT_TRUE(after[4].Calls("dbo.usp_players_load"));
            ASSERT_TRUE(after[5].Calls("dbo.usp_players_select")) << "패자는 비밀번호 확인부터 다시 한다";
            ASSERT_EQ(after[5].ownerId, static_cast<int64_t>(kRival));
            ASSERT_NO_FATAL_FAILURE(CompleteDb(4, LoadResult(0, ECharacterClass::Knight)));
            rivalReselect = 5;
        }

        // 이름 조회까지 보내고, 그 이름이 없다고(0행) 답한다.
        void LoginAsNewName(const std::string& playerName, const ECharacterClass characterClass)
        {
            ASSERT_NO_FATAL_FAILURE(SendLogin(playerName, characterClass));
            size_t select = 0;
            ASSERT_NO_FATAL_FAILURE(LastDbRequestCalling("dbo.usp_players_select", select));
            ASSERT_NO_FATAL_FAILURE(CompleteDb(select, Core::DbResult{Core::DbResultSet{}}));
        }
    };

    TEST_F(ClassLoginFlowTest, NewNameWithoutClassAsksForOneThenTheChosenClassIsCreatedAndEntered)
    {
        ClientConnects(kClient);
        ASSERT_NO_FATAL_FAILURE(Pump());

        // 1) 직업 없이: 아무것도 만들지 않고 고르라고 답한다.
        ASSERT_NO_FATAL_FAILURE(LoginAsNewName("class_new", ECharacterClass::None));
        EXPECT_EQ(DbRequests().size(), 1u) << "이름 조회 하나뿐 -- 계정을 만들지 않았다";
        auto results = LoginResults(TakeGateway(), kClient);
        ASSERT_EQ(results.size(), 1u);
        EXPECT_EQ(results[0].errorCode, EErrorCode::LoginClassRequired);
        EXPECT_EQ(results[0].characterClass, ECharacterClass::None);
        ASSERT_NE(Player(kClient), nullptr);
        EXPECT_FALSE(Player(kClient)->loginInProgress) << "같은 연결이 직업을 붙여 다시 보낼 수 있다";

        // 2) 마법사를 골라 다시: 그 직업으로 만든다.
        ASSERT_NO_FATAL_FAILURE(LoginAsNewName("class_new", ECharacterClass::Mage));
        size_t upsert = 0;
        ASSERT_NO_FATAL_FAILURE(LastDbRequestCalling("dbo.usp_players_upsert", upsert));
        const auto params = DbRequests().at(upsert).commands.at(0).params;   // DbRequests 는 사본이라 값으로 받는다
        ASSERT_EQ(params.size(), 4u) << "player_id, 이름, 해시, 직업";
        ASSERT_TRUE(std::holds_alternative<uint8_t>(params[3])) << "class_id 는 TINYINT";
        EXPECT_EQ(std::get<uint8_t>(params[3]), std::to_underlying(ECharacterClass::Mage));

        const auto proposed = std::get<int64_t>(params[0]);
        ASSERT_NO_FATAL_FAILURE(CompleteDb(upsert, Core::DbResult{Core::DbResultSet{Core::DbRow{proposed}}}));
        size_t load = 0;
        ASSERT_NO_FATAL_FAILURE(LastDbRequestCalling("dbo.usp_players_load", load));
        ASSERT_NO_FATAL_FAILURE(CompleteDb(load, LoadResult(0, ECharacterClass::Mage)));

        results = LoginResults(TakeGateway(), kClient);
        ASSERT_EQ(results.size(), 1u);
        EXPECT_EQ(results[0].errorCode, EErrorCode::Success);
        EXPECT_EQ(results[0].characterClass, ECharacterClass::Mage) << "로그인 결과에 직업";

        const auto enters = Only(TakeZoneStream(_zone1), PacketId::W2ZEnterZone);
        ASSERT_EQ(enters.size(), 1u);
        EXPECT_EQ(enters[0].As<Common::W2ZEnterZone>().characterClass, ECharacterClass::Mage) << "입장 패킷에 직업";
    }

    // 이미 있는 계정은 요청의 직업과 상관없이 DB 의 직업이다(조회 -> 적재, 생성 없음).
    TEST_F(ClassLoginFlowTest, ExistingAccountKeepsItsStoredClassWhateverTheRequestSays)
    {
        ClientConnects(kClient);
        ASSERT_NO_FATAL_FAILURE(Pump());
        ASSERT_NO_FATAL_FAILURE(SendLogin("class_old", ECharacterClass::Mage));
        size_t select = 0;
        ASSERT_NO_FATAL_FAILURE(LastDbRequestCalling("dbo.usp_players_select", select));
        ASSERT_NO_FATAL_FAILURE(CompleteDb(select, SelectResult(kNewPlayer, "class_old")));
        size_t load = 0;
        ASSERT_NO_FATAL_FAILURE(LastDbRequestCalling("dbo.usp_players_load", load));
        ASSERT_NO_FATAL_FAILURE(CompleteDb(load, LoadResult(0, ECharacterClass::Knight)));

        EXPECT_FALSE(std::ranges::any_of(DbRequests(), [](const auto& request) { return request.Calls("dbo.usp_players_upsert"); }));
        const auto results = LoginResults(TakeGateway(), kClient);
        ASSERT_EQ(results.size(), 1u);
        EXPECT_EQ(results[0].errorCode, EErrorCode::Success);
        EXPECT_EQ(results[0].characterClass, ECharacterClass::Knight);
        const auto enters = Only(TakeZoneStream(_zone1), PacketId::W2ZEnterZone);
        ASSERT_EQ(enters.size(), 1u);
        EXPECT_EQ(enters[0].As<Common::W2ZEnterZone>().characterClass, ECharacterClass::Knight);
    }

    // 레벨·경험치(Docs/levels.html): 적재 ④ 의 level, exp 가 로그인 결과와 존 입장 패킷에 그대로 실린다. 범위 밖(레벨 0)이면 적재 실패.
    TEST_F(ClassLoginFlowTest, StoredLevelGoesIntoTheLoginResultAndTheEnterZone)
    {
        ClientConnects(kClient);
        ASSERT_NO_FATAL_FAILURE(Pump());
        ASSERT_NO_FATAL_FAILURE(SendLogin("level_old", ECharacterClass::None));
        size_t select = 0;
        ASSERT_NO_FATAL_FAILURE(LastDbRequestCalling("dbo.usp_players_select", select));
        ASSERT_NO_FATAL_FAILURE(CompleteDb(select, SelectResult(kNewPlayer, "level_old")));
        size_t load = 0;
        ASSERT_NO_FATAL_FAILURE(LastDbRequestCalling("dbo.usp_players_load", load));
        ASSERT_NO_FATAL_FAILURE(CompleteDb(load, LoadResult(0, ECharacterClass::Mage, Common::LevelInfo{.level = 4, .exp = 7})));

        const auto results = LoginResults(TakeGateway(), kClient);
        ASSERT_EQ(results.size(), 1u);
        EXPECT_EQ(results[0].errorCode, EErrorCode::Success);
        EXPECT_EQ(results[0].level, (Common::LevelInfo{.level = 4, .exp = 7}));
        const auto enters = Only(TakeZoneStream(_zone1), PacketId::W2ZEnterZone);
        ASSERT_EQ(enters.size(), 1u);
        EXPECT_EQ(enters[0].As<Common::W2ZEnterZone>().level, (Common::LevelInfo{.level = 4, .exp = 7}));
    }

    TEST_F(ClassLoginFlowTest, LoadWithLevelZeroFailsTheLogin)
    {
        ClientConnects(kClient);
        ASSERT_NO_FATAL_FAILURE(Pump());
        ASSERT_NO_FATAL_FAILURE(SendLogin("level_bad", ECharacterClass::None));
        size_t select = 0;
        ASSERT_NO_FATAL_FAILURE(LastDbRequestCalling("dbo.usp_players_select", select));
        ASSERT_NO_FATAL_FAILURE(CompleteDb(select, SelectResult(kNewPlayer, "level_bad")));
        size_t load = 0;
        ASSERT_NO_FATAL_FAILURE(LastDbRequestCalling("dbo.usp_players_load", load));
        ASSERT_NO_FATAL_FAILURE(CompleteDb(load, LoadResult(0, ECharacterClass::Knight, Common::LevelInfo{.level = 0, .exp = 0})));

        const auto results = LoginResults(TakeGateway(), kClient);
        ASSERT_EQ(results.size(), 1u);
        EXPECT_EQ(results[0].errorCode, EErrorCode::LoginDbFailure);
        EXPECT_TRUE(Only(TakeZoneStream(_zone1), PacketId::W2ZEnterZone).empty());
    }

    // 모르는 직업 값은 DB 로 보내지 않는다(DB CHECK 에 걸려 "DB 실패"로 보이는 대신 입력 오류).
    TEST_F(ClassLoginFlowTest, UnknownClassValueIsRejectedBeforeTheDb)
    {
        ClientConnects(kClient);
        ASSERT_NO_FATAL_FAILURE(Pump());
        ASSERT_NO_FATAL_FAILURE(SendLogin("class_bad", static_cast<ECharacterClass>(9)));

        EXPECT_TRUE(DbRequests().empty());
        const auto results = LoginResults(TakeGateway(), kClient);
        ASSERT_EQ(results.size(), 1u);
        EXPECT_EQ(results[0].errorCode, EErrorCode::LoginInvalidInput);
    }

    // 적재 결과에 직업(④)이 없거나 모르는 값이면 들여보내지 않는다(SP·스키마가 이 빌드와 어긋난 것).
    TEST_F(ClassLoginFlowTest, LoadWithoutAValidClassFailsTheLogin)
    {
        ClientConnects(kClient);
        ASSERT_NO_FATAL_FAILURE(Pump());
        ASSERT_NO_FATAL_FAILURE(SendLogin("class_noset", ECharacterClass::None));
        size_t select = 0;
        ASSERT_NO_FATAL_FAILURE(LastDbRequestCalling("dbo.usp_players_select", select));
        ASSERT_NO_FATAL_FAILURE(CompleteDb(select, SelectResult(kNewPlayer, "class_noset")));
        size_t load = 0;
        ASSERT_NO_FATAL_FAILURE(LastDbRequestCalling("dbo.usp_players_load", load));
        ASSERT_NO_FATAL_FAILURE(CompleteDb(load, Core::DbResult{Core::DbResultSet{}, Core::DbResultSet{}, Core::DbResultSet{},
                                                                Core::DbResultSet{Core::DbRow{uint8_t{7}}}}));

        const auto results = LoginResults(TakeGateway(), kClient);
        ASSERT_EQ(results.size(), 1u);
        EXPECT_EQ(results[0].errorCode, EErrorCode::LoginDbFailure);
        EXPECT_TRUE(Only(TakeZoneStream(_zone1), PacketId::W2ZEnterZone).empty());
    }

    // 존 이동(핸드오프): 새 존의 입장 패킷에도 직업이 실린다. 새 존은 그 직업 줄로 Player 를 다시 만들므로 빠지면 마법사가
    // 경계를 넘는 순간 기사 수치가 된다(리뷰 C1-05).
    TEST_F(ClassLoginFlowTest, HandoffCarriesTheClassIntoTheTargetZone)
    {
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kClient, kNewPlayer, "class_handoff", 0, ECharacterClass::Mage));
        ASSERT_EQ(EnteredClasses(TakeZoneStream(_zone1), kClient), (std::vector{ECharacterClass::Mage}));

        ZoneSendsFor(_zone1, kNewPlayer, kClient, Common::Z2WZoneTransfer{.zoneId = ZoneId{1}, .x = 101.0f, .y = 50.0f});
        ASSERT_NO_FATAL_FAILURE(Pump());
        EXPECT_EQ(EnteredClasses(TakeZoneStream(_zone2), kClient), (std::vector{ECharacterClass::Mage})) << "새 존 입장에 직업";
    }

    // 갈 존이 없는 좌표로 넘으면 원래 존으로 되돌려 다시 들여보낸다(BasicProcessor::ReturnToSourceZone). 그 입장에도 직업.
    TEST_F(ClassLoginFlowTest, ReturnToTheSourceZoneCarriesTheClass)
    {
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kClient, kNewPlayer, "class_return", 0, ECharacterClass::Mage));
        (void)TakeZoneStream(_zone1);

        ZoneSendsFor(_zone1, kNewPlayer, kClient, Common::Z2WZoneTransfer{.zoneId = ZoneId{1}, .x = 50.0f, .y = -5.0f});
        ASSERT_NO_FATAL_FAILURE(Pump());
        EXPECT_TRUE(TakeZoneStream(_zone2).empty()) << "갈 존이 없다";
        EXPECT_EQ(EnteredClasses(TakeZoneStream(_zone1), kClient), (std::vector{ECharacterClass::Mage})) << "되돌린 입장에 직업";
    }

    // 같은 이름 동시 생성, 같은 비밀번호(리뷰 R2): 패자는 다시 조회해 비밀번호가 맞으면 승자가 만든 행으로 들어간다.
    // 직업은 패자가 요청한 마법사가 아니라 DB(승자가 만든 기사)다.
    // 같은 계정의 두 접속은 함께 살지 않으므로(살아 있는 앞 접속이 있으면 끊고 306, 4차 리뷰 C1-01) 승자가 먼저 나간 뒤에 패자의 조회를 끝낸다.
    TEST_F(ClassLoginFlowTest, LoserOfASimultaneousCreateWithTheSamePasswordEntersWithTheStoredClass)
    {
        size_t reselect = 0;
        PlayerId winner{};
        ASSERT_NO_FATAL_FAILURE(RaceToCreate("class_race_same", kPassword, reselect, winner));
        ClientDisconnects(kClient);
        ASSERT_NO_FATAL_FAILURE(Pump());
        ZoneSendsFor(_zone1, winner, kClient, Common::Z2WLeaveZoneDone{.zoneId = ZoneId{1}});
        ASSERT_NO_FATAL_FAILURE(Pump());
        ASSERT_EQ(Player(kClient), nullptr) << "승자가 나갔다";
        (void)TakeGateway();
        (void)TakeZoneStream(_zone1);

        ASSERT_NO_FATAL_FAILURE(CompleteDb(reselect, SelectResult(winner, "class_race_same")));
        size_t load = 0;
        ASSERT_NO_FATAL_FAILURE(LastDbRequestCalling("dbo.usp_players_load", load));
        EXPECT_EQ(std::get<int64_t>(DbRequests().at(load).commands.at(0).params[0]), winner.Value()) << "승자가 만든 행을 읽는다";
        ASSERT_NO_FATAL_FAILURE(CompleteDb(load, LoadResult(0, ECharacterClass::Knight)));

        EXPECT_EQ(std::ranges::count_if(DbRequests(), [](const auto& request) { return request.Calls("dbo.usp_players_upsert"); }), 2)
            << "다시 만들지 않는다";
        const auto results = LoginResults(TakeGateway(), kRival);
        ASSERT_EQ(results.size(), 1u);
        EXPECT_EQ(results[0].errorCode, EErrorCode::Success);
        EXPECT_EQ(results[0].playerId, winner.Value());
        EXPECT_EQ(results[0].characterClass, ECharacterClass::Knight) << "요청한 마법사가 아니라 DB 의 직업";
        EXPECT_EQ(EnteredClasses(TakeZoneStream(_zone1), kRival), (std::vector{ECharacterClass::Knight}));
    }

    // 같은 이름 동시 생성, 다른 비밀번호(리뷰 R2): 패자는 비밀번호가 틀려 들어가지 못한다(남의 계정으로 들어가지 않는다).
    TEST_F(ClassLoginFlowTest, LoserOfASimultaneousCreateWithAnotherPasswordIsRejected)
    {
        size_t reselect = 0;
        PlayerId winner{};
        ASSERT_NO_FATAL_FAILURE(RaceToCreate("class_race_other", "other-pw", reselect, winner));
        (void)TakeGateway();
        (void)TakeZoneStream(_zone1);

        ASSERT_NO_FATAL_FAILURE(CompleteDb(reselect, SelectResult(winner, "class_race_other")));
        EXPECT_EQ(DbRequests().size(), reselect + 1) << "적재로 가지 않는다";
        const auto results = LoginResults(TakeGateway(), kRival);
        ASSERT_EQ(results.size(), 1u);
        EXPECT_EQ(results[0].errorCode, EErrorCode::LoginWrongPassword);
        EXPECT_TRUE(EnteredClasses(TakeZoneStream(_zone1), kRival).empty()) << "입장 패킷이 없다";
        ASSERT_NE(Player(kRival), nullptr);
        EXPECT_FALSE(Player(kRival)->loginInProgress) << "다시 시도할 수 있다";
    }
}
