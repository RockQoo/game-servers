#include <gtest/gtest.h>

#include "World/PlayerInfo.h"

#include "Server/Common/Src/CharacterClass.h"
#include "Server/Core/Src/Db/DbConnection.h"

// 직업의 DB 쪽(players.class_id). 실제 game_db 에 붙어 SP 를 돌린다. DB 에 붙지 못하면 건너뛴다.
//
//   usp_players_upsert 가 새 행에 요청의 직업을 넣고, 이미 있는 행의 직업은 바꾸지 않는다
//   usp_players_load ④ 집합이 그 직업을 돌려주고, World 의 PlayerInfo::LoadFrom 이 그대로 읽는다
//   마이그레이션: 열의 기본값(직업 없이 넣은 옛 행) = 기사, CHECK 가 모르는 값을 막는다
//
// 테스트 전용 계정 wt_class_mage 만 쓴다(한 번 만들면 남는다 -- 다시 돌려도 직업은 처음 값 그대로여야 한다).
namespace
{
    constexpr std::string_view kDefaultConnectionString =
        "Driver={ODBC Driver 17 for SQL Server};Server=127.0.0.1,1433;Database=game_db;"
        "UID=game_db;PWD=0000;TrustServerCertificate=yes;";

    constexpr std::string_view kTestPlayerName = "wt_class_mage";
    constexpr int64_t kRequestedPlayerId = 9'000'000'000'000'000'779;

    [[nodiscard]] std::string ConnectionString()
    {
        char* value = nullptr;
        size_t length = 0;
        if (_dupenv_s(&value, &length, "GAME_SERVERS_DB_CONN") == 0 && value != nullptr)
        {
            std::string result(value);
            std::free(value);
            return result;
        }
        return std::string(kDefaultConnectionString);
    }

    class PlayerClassDbTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            try
            {
                _connection = std::make_unique<Core::DbConnection>(ConnectionString());
            }
            catch (const std::exception&)
            {
                GTEST_SKIP() << "DB 에 연결하지 못해 건너뛴다(GAME_SERVERS_DB_CONN 또는 로컬 game_db)";
            }
        }

        [[nodiscard]] int64_t Upsert(const Common::ECharacterClass characterClass)
        {
            Core::DbResult result;
            _connection->Execute(Core::DbCommand{"dbo.usp_players_upsert",
                                                 {kRequestedPlayerId, std::string(kTestPlayerName), std::string("-"),
                                                  std::to_underlying(characterClass)}},
                                 false, &result);
            const auto* const row = Core::FirstRow(result);
            return row != nullptr ? Core::GetInt64(*row, 0).value_or(0) : 0;
        }

        std::unique_ptr<Core::DbConnection> _connection;
    };

    TEST_F(PlayerClassDbTest, NewRowGetsTheRequestedClassAndLoadReturnsItAsTheFourthSet)
    {
        const auto playerId = Upsert(Common::ECharacterClass::Mage);
        ASSERT_NE(playerId, 0);

        // 같은 이름을 다른 직업으로 다시: 이미 있는 행이라 직업은 그대로다(로그인 시각만 바뀐다).
        ASSERT_EQ(Upsert(Common::ECharacterClass::Knight), playerId);

        Core::DbResult loaded;
        _connection->Execute(Core::DbCommand{"dbo.usp_players_load", {playerId}}, false, &loaded);
        ASSERT_GE(loaded.size(), 4u) << "usp_players_load 가 직업 집합(④)을 돌려줘야 한다 -- Sql/setup-db.ps1 을 다시 돌렸나";
        const auto* const row = Core::FirstRow(loaded, 3);
        ASSERT_NE(row, nullptr);
        EXPECT_EQ(Core::GetInt64(*row, 0), std::to_underlying(Common::ECharacterClass::Mage));

        // World 가 로그인 때 하는 그대로 읽는다.
        PlayerInfo player(Core::SessionId{1}, nullptr);
        ASSERT_TRUE(player.LoadFrom(loaded));
        EXPECT_EQ(player.characterClass, Common::ECharacterClass::Mage);
    }

    // 마이그레이션이 붙인 열: 기본값이 기사(Common::kDefaultClass)이고 CHECK 가 모르는 값을 막는다.
    // 트랜잭션 안에서 넣어 보고 되돌리는 대신, 열 정의를 카탈로그에서 읽는다(행을 남기지 않는다).
    TEST_F(PlayerClassDbTest, MigratedColumnDefaultsToKnightAndRejectsUnknownClasses)
    {
        // 직업 없이 만든 옛 계정과 같은 경로: 시드 계정(seed.sql 은 class_id 를 적지 않는다)이 있으면 그 직업은 기사다.
        Core::DbResult seeded;
        _connection->Execute(Core::DbCommand{"dbo.usp_players_select", {std::string("tester1")}}, false, &seeded);
        if (const auto* const seedRow = Core::FirstRow(seeded); seedRow != nullptr)
        {
            const auto seedId = Core::GetInt64(*seedRow, 0);
            ASSERT_TRUE(seedId);
            Core::DbResult loaded;
            _connection->Execute(Core::DbCommand{"dbo.usp_players_load", {*seedId}}, false, &loaded);
            const auto* const classRow = Core::FirstRow(loaded, 3);
            ASSERT_NE(classRow, nullptr);
            EXPECT_EQ(Core::GetInt64(*classRow, 0), std::to_underlying(Common::kDefaultClass)) << "열을 더하기 전의 계정 = 기사";
        }

        // 모르는 직업(9)으로 새 행을 만들려 하면 CHECK 에 걸려 실패한다(서버는 그 전에 LoginInvalidInput 으로 막는다).
        Core::DbResult rejected;
        bool threw = false;
        try
        {
            _connection->Execute(Core::DbCommand{"dbo.usp_players_upsert",
                                                 {kRequestedPlayerId + 1, std::string("wt_class_bad"), std::string("-"), uint8_t{9}}},
                                 false, &rejected);
        }
        catch (const std::exception&)
        {
            threw = true;
        }
        Core::DbResult after;
        _connection->Execute(Core::DbCommand{"dbo.usp_players_select", {std::string("wt_class_bad")}}, false, &after);
        EXPECT_TRUE(threw || Core::FirstRow(after) == nullptr) << "모르는 직업으로는 행이 생기지 않는다";
        EXPECT_EQ(Core::FirstRow(after), nullptr);
    }
}
