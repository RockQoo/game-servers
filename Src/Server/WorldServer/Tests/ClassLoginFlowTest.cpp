#include "WorldFlowHarness.h"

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
        // 새 계정의 playerId 는 RUID 로 발급한다(LoginProcessor::CreatePlayer). 다른 흐름 TC 는 생성까지 가지 않아 여기서만 Init.
        static void SetUpTestSuite()
        {
            if (!Core::Ruid::IsInitialized())
            {
                Core::Ruid::Init(1);
            }
        }

        void SendLogin(const std::string& playerName, const ECharacterClass characterClass,
                       const Core::SessionId clientSessionId = kClient, const std::string_view password = kPassword)
        {
            GatewaySendsFor(clientSessionId,
                            Common::C2WLogin{.playerName = playerName, .password = std::string(password),
                                             .characterClass = characterClass});
            ASSERT_NO_FATAL_FAILURE(Pump());
        }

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

        // 같은 이름을 두 연결이 다른 직업으로 동시에 만든다: 패자(kRival)의 upsert 는 승자의 playerId 를 돌려준다(SP 의 MERGE MATCHED).
        // 승자의 로그인은 끝까지 끝내고, 패자가 다시 하는 조회의 요청 번호를 돌려준다.
        void RaceToCreate(const std::string& playerName, const std::string_view rivalPassword, size_t& rivalReselect,
                          PlayerId& winnerId)
        {
            ClientConnects(kClient);
            ClientConnects(kRival);
            ASSERT_NO_FATAL_FAILURE(Pump());
            ASSERT_NO_FATAL_FAILURE(SendLogin(playerName, ECharacterClass::Knight, kClient));
            ASSERT_NO_FATAL_FAILURE(SendLogin(playerName, ECharacterClass::Mage, kRival, rivalPassword));
            ASSERT_EQ(DbRequests().size(), 2u);
            ASSERT_TRUE(DbRequests()[0].HasProcedure("dbo.usp_players_select")
                        && DbRequests()[1].HasProcedure("dbo.usp_players_select"));

            // DB 레인은 하나라 요청 번호 순서대로 끝낸다.
            ASSERT_NO_FATAL_FAILURE(CompleteDb(0, Core::DbResult{Core::DbResultSet{}}));
            ASSERT_NO_FATAL_FAILURE(CompleteDb(1, Core::DbResult{Core::DbResultSet{}}));
            const auto requests = DbRequests();
            ASSERT_EQ(requests.size(), 4u) << "둘 다 생성으로 갔다";
            ASSERT_TRUE(requests[2].HasProcedure("dbo.usp_players_upsert")
                        && requests[3].HasProcedure("dbo.usp_players_upsert"));
            ASSERT_EQ(requests[2].ownerId, static_cast<int64_t>(kClient));
            ASSERT_EQ(std::get<uint8_t>(requests[3].commands.at(0).params[3]),
                      std::to_underlying(ECharacterClass::Mage));

            winnerId = PlayerId{std::get<int64_t>(requests[2].commands.at(0).params[0])};
            ASSERT_NO_FATAL_FAILURE(CompleteDb(2, Core::DbResult{Core::DbResultSet{Core::DbRow{winnerId.Value()}}}));
            ASSERT_NO_FATAL_FAILURE(CompleteDb(3, Core::DbResult{Core::DbResultSet{Core::DbRow{winnerId.Value()}}}));

            const auto afterRequests = DbRequests();
            ASSERT_EQ(afterRequests.size(), 6u);
            ASSERT_TRUE(afterRequests[4].HasProcedure("dbo.usp_players_load"));
            ASSERT_TRUE(afterRequests[5].HasProcedure("dbo.usp_players_select")) << "패자는 비밀번호 확인부터 다시 한다";
            ASSERT_EQ(afterRequests[5].ownerId, static_cast<int64_t>(kRival));
            ASSERT_NO_FATAL_FAILURE(CompleteDb(4, LoadResult(0, ECharacterClass::Knight)));
            rivalReselect = 5;
        }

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

        ASSERT_NO_FATAL_FAILURE(LoginAsNewName("class_new", ECharacterClass::None));
        EXPECT_EQ(DbRequests().size(), 1u) << "이름 조회 하나뿐 -- 계정을 만들지 않았다";
        auto results = LoginResults(TakeGateway(), kClient);
        ASSERT_EQ(results.size(), 1u);
        EXPECT_EQ(results[0].errorCode, EErrorCode::LoginClassRequired);
        EXPECT_EQ(results[0].characterClass, ECharacterClass::None);
        ASSERT_NE(Player(kClient), nullptr);
        EXPECT_FALSE(Player(kClient)->isLoginInProgress) << "같은 연결이 직업을 붙여 다시 보낼 수 있다";

        ASSERT_NO_FATAL_FAILURE(LoginAsNewName("class_new", ECharacterClass::Mage));
        size_t upsert = 0;
        ASSERT_NO_FATAL_FAILURE(LastDbRequestCalling("dbo.usp_players_upsert", upsert));
        // DbRequests 는 사본이라 값으로 받는다
        const auto params = DbRequests().at(upsert).commands.at(0).params;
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

        EXPECT_FALSE(std::ranges::any_of(DbRequests(), [](const auto& request)
        {
            return request.HasProcedure("dbo.usp_players_upsert");
        }));
        const auto results = LoginResults(TakeGateway(), kClient);
        ASSERT_EQ(results.size(), 1u);
        EXPECT_EQ(results[0].errorCode, EErrorCode::Success);
        EXPECT_EQ(results[0].characterClass, ECharacterClass::Knight);
        const auto enters = Only(TakeZoneStream(_zone1), PacketId::W2ZEnterZone);
        ASSERT_EQ(enters.size(), 1u);
        EXPECT_EQ(enters[0].As<Common::W2ZEnterZone>().characterClass, ECharacterClass::Knight);
    }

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
        ASSERT_NO_FATAL_FAILURE(
            CompleteDb(load, LoadResult(0, ECharacterClass::Mage, Common::LevelInfo{.level = 4, .exp = 7})));

        const auto results = LoginResults(TakeGateway(), kClient);
        ASSERT_EQ(results.size(), 1u);
        EXPECT_EQ(results[0].errorCode, EErrorCode::Success);
        EXPECT_EQ(results[0].level, (Common::LevelInfo{.level = 4, .exp = 7}));
        const auto enters = Only(TakeZoneStream(_zone1), PacketId::W2ZEnterZone);
        ASSERT_EQ(enters.size(), 1u);
        EXPECT_EQ(enters[0].As<Common::W2ZEnterZone>().level, (Common::LevelInfo{.level = 4, .exp = 7}));
    }

    // 같은 계정의 두 접속은 함께 살지 않아(앞 접속이 살아 있으면 끊고 306) 승자가 먼저 나간 뒤에 패자의 조회를 끝낸다.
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

        EXPECT_EQ(std::ranges::count_if(DbRequests(), [](const auto& request)
                                        { return request.HasProcedure("dbo.usp_players_upsert"); }),
                  2) << "다시 만들지 않는다";
        const auto results = LoginResults(TakeGateway(), kRival);
        ASSERT_EQ(results.size(), 1u);
        EXPECT_EQ(results[0].errorCode, EErrorCode::Success);
        EXPECT_EQ(results[0].playerId, winner.Value());
        EXPECT_EQ(results[0].characterClass, ECharacterClass::Knight) << "요청한 마법사가 아니라 DB 의 직업";
        EXPECT_EQ(EnteredClasses(TakeZoneStream(_zone1), kRival), (std::vector{ECharacterClass::Knight}));
    }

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
        EXPECT_FALSE(Player(kRival)->isLoginInProgress) << "다시 시도할 수 있다";
    }
}
