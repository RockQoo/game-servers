#include <gtest/gtest.h>

#include "World/PlayerInfo.h"

#include "Server/Common/Src/CharacterClass.h"
#include "Server/Core/Src/Db/DbConnection.h"

#include <sql.h>
#include <sqlext.h>

// 직업의 DB 쪽(players.class_id). 실제 game_db 에 붙어 SP 를 돌린다. DB 에 붙지 못하면 건너뛴다.
//
//   usp_players_upsert 가 새 행에 요청의 직업을 넣고, 이미 있는 행의 직업은 바꾸지 않는다
//   usp_players_load ④ 집합이 그 직업을 돌려주고, World 의 PlayerInfo::LoadFrom 이 그대로 읽는다
//   열 정의: 직업 없이 넣은 행 = 기사(기본값), CHECK 가 모르는 값을 막는다 -- 트랜잭션 안에서 넣어 보고 되돌린다(행을 남기지 않는다)
//   마이그레이션 경로: 열이 없던 표에 Sql/players.sql 의 그 ALTER 문을 그대로 돌리면 기존 행이 기사로 채워진다 -- 전역 임시 표(##)에서
//
// 남는 행은 테스트 전용 계정 wt_class_mage 하나다(한 번 만들면 남는다 -- 다시 돌려도 직업은 처음 값 그대로여야 한다).
namespace
{
    constexpr std::string_view kDefaultConnectionString =
        "Driver={ODBC Driver 17 for SQL Server};Server=127.0.0.1,1433;Database=game_db;"
        "UID=game_db;PWD=0000;TrustServerCertificate=yes;";

    constexpr std::string_view kTestPlayerName = "wt_class_mage";
    constexpr int64_t kRequestedPlayerId = 9'000'000'000'000'000'779;

    // 넣어 보고 되돌리는 행의 id·이름. 커밋하지 않으므로 남지 않는다.
    constexpr int64_t kProbePlayerId = 9'000'000'000'000'000'780;
    constexpr std::string_view kProbePlayerName = "wt_class_probe";

    // SQL Server 의 제약 위반 오류 번호(CHECK·FK 등).
    constexpr int64_t kConstraintViolation = 547;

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

    [[nodiscard]] std::wstring Widen(const std::string_view text)
    {
        const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
        std::wstring result(static_cast<size_t>(length), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), length);
        return result;
    }

    // 임의 SQL 을 보내는 연결(DbConnection 은 SP 호출만 한다). DbTests 의 관리 연결과 같은 모양이고, 첫 결과의 첫 값을
    // 정수로 읽는 Scalar 를 더했다. 연결이 끊기면 만든 전역 임시 표와 열린 트랜잭션은 SQL Server 가 치운다.
    class AdminConnection
    {
    public:
        AdminConnection() = default;
        AdminConnection(const AdminConnection&) = delete;
        AdminConnection& operator=(const AdminConnection&) = delete;

        [[nodiscard]] bool Open(const std::string& connectionString)
        {
            if (!SQL_SUCCEEDED(SQLAllocHandle(SQL_HANDLE_ENV, SQL_NULL_HANDLE, &_environment)))
            {
                return false;
            }
            SQLSetEnvAttr(_environment, SQL_ATTR_ODBC_VERSION, reinterpret_cast<SQLPOINTER>(SQL_OV_ODBC3), 0);
            if (!SQL_SUCCEEDED(SQLAllocHandle(SQL_HANDLE_DBC, _environment, &_connection)))
            {
                return false;
            }
            auto wide = Widen(connectionString);
            const SQLRETURN ret = SQLDriverConnectW(_connection, nullptr, reinterpret_cast<SQLWCHAR*>(wide.data()),
                                                    SQL_NTS, nullptr, 0, nullptr, SQL_DRIVER_NOPROMPT);
            _connected = SQL_SUCCEEDED(ret);
            return _connected;
        }

        void Run(const std::string_view batch)
        {
            SQLHSTMT statement = nullptr;
            ASSERT_TRUE(SQL_SUCCEEDED(SQLAllocHandle(SQL_HANDLE_STMT, _connection, &statement)));
            auto wide = Widen(batch);
            const SQLRETURN ret = SQLExecDirectW(statement, reinterpret_cast<SQLWCHAR*>(wide.data()), SQL_NTS);
            SQLFreeHandle(SQL_HANDLE_STMT, statement);
            ASSERT_TRUE(SQL_SUCCEEDED(ret) || ret == SQL_NO_DATA) << batch;
        }

        // 결과 집합이 나올 때까지 넘기고, 그 첫 줄 첫 값. 결과가 없거나 NULL 이면 nullopt.
        [[nodiscard]] std::optional<int64_t> Scalar(const std::string_view batch)
        {
            SQLHSTMT statement = nullptr;
            if (!SQL_SUCCEEDED(SQLAllocHandle(SQL_HANDLE_STMT, _connection, &statement)))
            {
                ADD_FAILURE() << "문장 핸들을 못 만들었다";
                return std::nullopt;
            }
            std::optional<int64_t> value;
            auto wide = Widen(batch);
            SQLRETURN ret = SQLExecDirectW(statement, reinterpret_cast<SQLWCHAR*>(wide.data()), SQL_NTS);
            while (SQL_SUCCEEDED(ret))
            {
                SQLSMALLINT columns = 0;
                SQLNumResultCols(statement, &columns);
                if (columns > 0)
                {
                    if (SQL_SUCCEEDED(SQLFetch(statement)))
                    {
                        SQLBIGINT number = 0;
                        SQLLEN indicator = 0;
                        if (SQL_SUCCEEDED(SQLGetData(statement, 1, SQL_C_SBIGINT, &number, 0, &indicator)) &&
                            indicator != SQL_NULL_DATA)
                        {
                            value = number;
                        }
                    }
                    break;
                }
                ret = SQLMoreResults(statement);
            }
            EXPECT_TRUE(SQL_SUCCEEDED(ret) || ret == SQL_NO_DATA) << batch;
            SQLFreeHandle(SQL_HANDLE_STMT, statement);
            return value;
        }

        ~AdminConnection()
        {
            if (_connected)
            {
                SQLDisconnect(_connection);
            }
            if (_connection != nullptr)
            {
                SQLFreeHandle(SQL_HANDLE_DBC, _connection);
            }
            if (_environment != nullptr)
            {
                SQLFreeHandle(SQL_HANDLE_ENV, _environment);
            }
        }

    private:
        SQLHENV _environment{};
        SQLHDBC _connection{};
        bool _connected{false};
    };

    // Sql/players.sql 의 class_id 마이그레이션 문(IF COL_LENGTH ... 부터 GO 앞까지). 테스트가 따로 적으면 파일과 어긋나도 통과한다.
    [[nodiscard]] std::string ClassMigrationStatement()
    {
        const auto path = std::filesystem::path(__FILE__).parent_path() / "../../../Sql/players.sql";
        std::ifstream file(path, std::ios::binary);
        if (!file)
        {
            ADD_FAILURE() << "players.sql 을 못 열었다: " << path.string();
            return {};
        }
        const std::string text{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
        constexpr std::string_view kStart = "IF COL_LENGTH('dbo.players', 'class_id') IS NULL";
        const auto begin = text.find(kStart);
        const auto end = begin == std::string::npos ? std::string::npos : text.find("\nGO", begin);
        if (end == std::string::npos)
        {
            ADD_FAILURE() << "players.sql 에 class_id 마이그레이션 문이 없다";
            return {};
        }
        return text.substr(begin, end - begin);
    }

    // 표 이름과 제약 이름만 바꾼다(전역 임시 표는 tempdb 에 있어 제약 이름이 game_db 의 것과 겹치지 않게).
    [[nodiscard]] std::string Retarget(std::string statement, const std::string_view from, const std::string_view to)
    {
        for (auto at = statement.find(from); at != std::string::npos; at = statement.find(from, at + to.size()))
        {
            statement.replace(at, from.size(), to);
        }
        return statement;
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
            ASSERT_TRUE(_admin.Open(ConnectionString())) << "SP 연결은 됐는데 관리 연결이 안 된다";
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

        // 트랜잭션 안에서 batch 를 돌리고 그 첫 값을 읽은 뒤 되돌린다. 남은 행이 없는지도 본다.
        [[nodiscard]] std::optional<int64_t> TryAndRollBack(const std::string_view batch)
        {
            const auto value = _admin.Scalar(std::format("SET NOCOUNT ON; BEGIN TRANSACTION; {}", batch));
            _admin.Run("IF @@TRANCOUNT > 0 ROLLBACK TRANSACTION;");
            EXPECT_EQ(_admin.Scalar(std::format("SELECT COUNT(*) FROM dbo.players WHERE player_id = {};", kProbePlayerId)), 0)
                << "되돌렸는데 행이 남았다";
            return value;
        }

        std::unique_ptr<Core::DbConnection> _connection;
        AdminConnection _admin;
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

    // 지금 game_db 의 열 정의: 직업을 적지 않고 넣은 행(열을 더하기 전의 INSERT 와 같은 모양)은 기사(Common::kDefaultClass)이고,
    // CHECK 가 모르는 값(9)을 막는다. 시드 계정에 기대지 않고 트랜잭션 안에서 직접 넣어 보고 되돌린다.
    TEST_F(PlayerClassDbTest, ColumnDefaultsToKnightAndRejectsUnknownClasses)
    {
        const auto defaulted = TryAndRollBack(std::format(
            "INSERT INTO dbo.players (player_id, player_name, password_hash) VALUES ({0}, N'{1}', N'-'); "
            "SELECT class_id FROM dbo.players WHERE player_id = {0};",
            kProbePlayerId, kProbePlayerName));
        EXPECT_EQ(defaulted, std::to_underlying(Common::kDefaultClass)) << "직업 없이 넣은 행 = 기사";

        // 서버는 그 전에 LoginInvalidInput 으로 막는다(ClassLoginFlowTest). 이것은 DB 쪽 안전망.
        const auto rejected = TryAndRollBack(std::format(
            "BEGIN TRY INSERT INTO dbo.players (player_id, player_name, password_hash, class_id) VALUES ({}, N'{}', N'-', 9); "
            "SELECT 0; END TRY BEGIN CATCH SELECT ERROR_NUMBER(); END CATCH;",
            kProbePlayerId, kProbePlayerName));
        EXPECT_EQ(rejected, kConstraintViolation) << "모르는 직업은 CHECK 에 걸린다";

        const auto accepted = TryAndRollBack(std::format(
            "INSERT INTO dbo.players (player_id, player_name, password_hash, class_id) VALUES ({0}, N'{1}', N'-', {2}); "
            "SELECT class_id FROM dbo.players WHERE player_id = {0};",
            kProbePlayerId, kProbePlayerName, std::to_underlying(Common::ECharacterClass::Mage)));
        EXPECT_EQ(accepted, std::to_underlying(Common::ECharacterClass::Mage)) << "코드의 직업은 들어간다";
    }

    // 마이그레이션 경로: class_id 가 없던 옛 표(행 둘)에 players.sql 의 ALTER 문을 그대로 돌리면 기존 행이 기사로 채워지고,
    // 다시 돌려도(setup-db.ps1 은 매번 전부 적용한다) 아무것도 하지 않는다. 옛 표는 전역 임시 표로 흉내 낸다.
    TEST_F(PlayerClassDbTest, MigrationFillsExistingRowsWithKnightAndIsRerunnable)
    {
        const auto statement = ClassMigrationStatement();
        ASSERT_FALSE(statement.empty());
        auto migration = Retarget(statement, "COL_LENGTH('dbo.players'", "COL_LENGTH('tempdb..##wt_players_old'");
        migration = Retarget(migration, "ALTER TABLE dbo.players", "ALTER TABLE ##wt_players_old");
        migration = Retarget(migration, "df_players_class", "df_wt_players_old_class");
        migration = Retarget(migration, "ck_players_class", "ck_wt_players_old_class");
        ASSERT_EQ(migration.find("dbo.players"), std::string::npos) << "진짜 표를 건드리지 않는다:\n" << migration;

        _admin.Run("IF OBJECT_ID('tempdb..##wt_players_old') IS NOT NULL DROP TABLE ##wt_players_old;");
        _admin.Run("CREATE TABLE ##wt_players_old (player_id BIGINT NOT NULL PRIMARY KEY, player_name NVARCHAR(32) NOT NULL);");
        _admin.Run("INSERT INTO ##wt_players_old (player_id, player_name) VALUES (1, N'old_a'), (2, N'old_b');");
        ASSERT_EQ(_admin.Scalar("SELECT COL_LENGTH('tempdb..##wt_players_old', 'class_id');"), std::nullopt) << "옛 표에는 열이 없다";

        _admin.Run(migration);
        EXPECT_EQ(_admin.Scalar("SELECT COUNT(*) FROM ##wt_players_old WHERE class_id = 1;"), 2) << "기존 행 전부 기사";
        _admin.Run(migration);   // 두 번째는 열이 있어 건너뛴다(오류 없이)
        EXPECT_EQ(_admin.Scalar("SELECT COUNT(*) FROM ##wt_players_old;"), 2);
        EXPECT_EQ(_admin.Scalar("SELECT COUNT(*) FROM tempdb.sys.check_constraints "
                                "WHERE parent_object_id = OBJECT_ID('tempdb..##wt_players_old');"),
                  1)
            << "CHECK 도 한 번만 붙었다";

        _admin.Run("DROP TABLE ##wt_players_old;");
    }
}
