#include "WorldFlowHarness.h"

// 직업 선택 로그인(2026-12-06). 받침은 WorldFlowHarness.h(진짜 BASIC·DB 레인 + 가짜 DB).
//
//   없는 이름 + 직업 없음  -> 만들지 않고 LoginClassRequired(307). 같은 연결이 직업을 붙여 다시 보낼 수 있다
//   없는 이름 + 직업       -> usp_players_upsert 에 그 직업 -> 적재(④ 직업) -> 로그인 결과·입장 패킷에 직업
//   있는 이름              -> 요청의 직업은 무시하고 DB(적재 ④)의 직업으로 들어간다
//   모르는 직업 값         -> DB 에 가지 않고 LoginInvalidInput
namespace
{
    using namespace WorldFlow;
    using Common::ECharacterClass;

    constexpr Core::SessionId kClient = 21;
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

        void SendLogin(const std::string& playerName, const ECharacterClass characterClass)
        {
            GatewaySendsFor(kClient, Common::C2WLogin{.playerName = playerName, .password = std::string(kPassword),
                                                      .characterClass = characterClass});
            ASSERT_NO_FATAL_FAILURE(Pump());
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
}
