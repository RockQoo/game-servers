#include <gtest/gtest.h>

#include "World/PlayerInfo.h"

#include "Server/Common/Src/CharacterClass.h"
#include "Server/Common/Src/LevelInfo.h"
#include "Server/Common/Src/Packet/ZoneLinkPackets.h"
#include "Server/Common/Src/TaskKind.h"
#include "Server/Core/Src/Db/DbConnection.h"
#include "Server/Core/Src/Packet/ByteWriter.h"

#include <sql.h>
#include <sqlext.h>

// 실제 game_db 에 붙는다(못 붙으면 건너뜀). 남는 행은 테스트 전용 계정 wt_class_mage·wt_level 둘뿐이다
// (다시 돌려도 wt_class_mage 의 직업은 처음 값 그대로여야 하고, wt_level 은 테스트마다 레벨 1·경험치 0 으로 되돌린다).
// 열 정의는 트랜잭션 안에서 넣어 보고 되돌리고, 마이그레이션은 전역 임시 표(##)에서 본다.
namespace
{
    constexpr std::string_view kDefaultConnectionString =
        "Driver={ODBC Driver 17 for SQL Server};Server=127.0.0.1,1433;Database=game_db;"
        "UID=game_db;PWD=0000;TrustServerCertificate=yes;";

    constexpr std::string_view kTestPlayerName = "wt_class_mage";
    constexpr int64_t kRequestedPlayerId = 9'000'000'000'000'000'779;

    // 넣어 보고 되돌리는 행. 커밋하지 않으므로 남지 않는다.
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
        const int32_t length =
            MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int32_t>(text.size()), nullptr, 0);
        std::wstring result(static_cast<size_t>(length), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int32_t>(text.size()), result.data(), length);
        return result;
    }

    // 임의 SQL 을 보내는 연결(DbConnection 은 SP 호출만 한다). 연결이 끊기면 전역 임시 표와 열린 트랜잭션은 SQL Server 가 치운다.
    class AdminConnection
    {
    public:
        AdminConnection() = default;
        AdminConnection(const AdminConnection&) = delete;
        AdminConnection& operator=(const AdminConnection&) = delete;

        [[nodiscard]] bool TryOpen(const std::string& connectionString)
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
            _isConnected = SQL_SUCCEEDED(ret);
            return _isConnected;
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
            if (_isConnected)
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
        bool _isConnected{false};
    };

    // players.sql 의 마이그레이션 문을 그대로 읽는다: 테스트가 따로 적으면 파일과 어긋나도 통과한다.
    [[nodiscard]] std::string MigrationStatement(const std::string_view column)
    {
        const auto path = std::filesystem::path(__FILE__).parent_path() / "../../Sql/players.sql";
        std::ifstream file(path, std::ios::binary);
        if (!file)
        {
            ADD_FAILURE() << "players.sql 을 못 열었다: " << path.string();
            return {};
        }
        const std::string text{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
        const auto start = std::format("IF COL_LENGTH('dbo.players', '{}') IS NULL", column);
        const auto begin = text.find(start);
        const auto end = begin == std::string::npos ? std::string::npos : text.find("\nGO", begin);
        if (end == std::string::npos)
        {
            ADD_FAILURE() << "players.sql 에 " << column << " 마이그레이션 문이 없다";
            return {};
        }
        return text.substr(begin, end - begin);
    }

    // 제약 이름도 바꾼다: 전역 임시 표는 tempdb 에 있어 game_db 의 제약 이름과 겹치지 않게.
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
            ASSERT_TRUE(_admin.TryOpen(ConnectionString())) << "SP 연결은 됐는데 관리 연결이 안 된다";
        }

        [[nodiscard]] int64_t Upsert(const Common::ECharacterClass characterClass)
        {
            Core::DbResult resultSets;
            _connection->Execute(Core::DbCommand{"dbo.usp_players_upsert",
                                                 {kRequestedPlayerId, std::string(kTestPlayerName), std::string("-"),
                                                  std::to_underlying(characterClass)}},
                                 false, &resultSets);
            const auto* const rowValues = Core::FirstRow(resultSets);
            return rowValues != nullptr ? Core::GetInt64(*rowValues, 0).value_or(0) : 0;
        }

        [[nodiscard]] std::optional<int64_t> TryAndRollBack(const std::string_view batch)
        {
            const auto value = _admin.Scalar(std::format("SET NOCOUNT ON; BEGIN TRANSACTION; {}", batch));
            _admin.Run("IF @@TRANCOUNT > 0 ROLLBACK TRANSACTION;");
            EXPECT_EQ(
                _admin.Scalar(std::format("SELECT COUNT(*) FROM dbo.players WHERE player_id = {};", kProbePlayerId)), 0)
                << "되돌렸는데 행이 남았다";
            return value;
        }

        Core::DbConnection::UPtr _connection;
        AdminConnection _admin;
    };

    TEST_F(PlayerClassDbTest, NewRowGetsTheRequestedClassAndLoadReturnsItAsTheFourthSet)
    {
        const auto playerId = Upsert(Common::ECharacterClass::Mage);
        ASSERT_NE(playerId, 0);

        // 이미 있는 행이라 직업은 그대로다(로그인 시각만 바뀐다).
        ASSERT_EQ(Upsert(Common::ECharacterClass::Knight), playerId);

        Core::DbResult loadedResultSets;
        _connection->Execute(Core::DbCommand{"dbo.usp_players_load", {playerId}}, false, &loadedResultSets);
        ASSERT_GE(loadedResultSets.size(), 4u)
            << "usp_players_load 가 직업 집합(④)을 돌려줘야 한다 -- Src/Server/Sql/setup-db.ps1 을 다시 돌렸나";
        const auto* const rowValues = Core::FirstRow(loadedResultSets, 3);
        ASSERT_NE(rowValues, nullptr);
        EXPECT_EQ(Core::GetInt64(*rowValues, 0), std::to_underlying(Common::ECharacterClass::Mage));

        PlayerInfo player(Core::SessionId{1}, nullptr, std::chrono::steady_clock::time_point{});
        ASSERT_TRUE(player.TryLoadFrom(loadedResultSets));
        EXPECT_EQ(player.characterClass, Common::ECharacterClass::Mage);
    }

    // 직업을 적지 않은 INSERT = 열을 더하기 전 코드의 모양. 시드 계정에 기대지 않고 직접 넣어 보고 되돌린다.
    TEST_F(PlayerClassDbTest, ColumnDefaultsToKnightAndRejectsUnknownClasses)
    {
        const auto defaulted = TryAndRollBack(std::format(
            "INSERT INTO dbo.players (player_id, player_name, password_hash) VALUES ({0}, N'{1}', N'-'); "
            "SELECT class_id FROM dbo.players WHERE player_id = {0};",
            kProbePlayerId, kProbePlayerName));
        EXPECT_EQ(defaulted, std::to_underlying(Common::kDefaultClass)) << "직업 없이 넣은 행 = 기사";

        // 서버는 그 전에 LoginInvalidInput 으로 막는다(ClassLoginFlowTest). 이것은 DB 쪽 안전망.
        const auto rejected = TryAndRollBack(std::format(
            "BEGIN TRY INSERT INTO dbo.players (player_id, player_name, password_hash, class_id) "
            "VALUES ({}, N'{}', N'-', 9); "
            "SELECT 0; END TRY BEGIN CATCH SELECT ERROR_NUMBER(); END CATCH;",
            kProbePlayerId, kProbePlayerName));
        EXPECT_EQ(rejected, kConstraintViolation) << "모르는 직업은 CHECK 에 걸린다";
    }

    TEST_F(PlayerClassDbTest, EveryPlayableClassPassesTheCheck)
    {
        // 직업을 늘리고 ck_players_class 교체 배치를 빠뜨리면 여기서 걸린다.
        for (const auto value : Common::kECharacterClassValues)
        {
            if (!Common::IsPlayableClass(value))
            {
                continue;
            }
            const auto accepted = TryAndRollBack(std::format(
                "INSERT INTO dbo.players (player_id, player_name, password_hash, class_id) "
                "VALUES ({0}, N'{1}', N'-', {2}); "
                "SELECT class_id FROM dbo.players WHERE player_id = {0};",
                kProbePlayerId, kProbePlayerName, std::to_underlying(value)));
            EXPECT_EQ(accepted, std::to_underlying(value)) << "코드의 직업은 들어간다";
        }
    }

    // 두 번 돌리는 이유: setup-db.ps1 은 매번 전부 적용한다.
    TEST_F(PlayerClassDbTest, MigrationFillsExistingRowsWithKnightAndIsRerunnable)
    {
        const auto statement = MigrationStatement("class_id");
        ASSERT_FALSE(statement.empty());
        auto migration = Retarget(statement, "COL_LENGTH('dbo.players'", "COL_LENGTH('tempdb..##wt_players_old'");
        migration = Retarget(migration, "ALTER TABLE dbo.players", "ALTER TABLE ##wt_players_old");
        migration = Retarget(migration, "df_players_class", "df_wt_players_old_class");
        migration = Retarget(migration, "ck_players_class", "ck_wt_players_old_class");
        ASSERT_EQ(migration.find("dbo.players"), std::string::npos) << "진짜 표를 건드리지 않는다:\n" << migration;

        _admin.Run("IF OBJECT_ID('tempdb..##wt_players_old') IS NOT NULL DROP TABLE ##wt_players_old;");
        _admin.Run("CREATE TABLE ##wt_players_old "
                   "(player_id BIGINT NOT NULL PRIMARY KEY, player_name NVARCHAR(32) NOT NULL);");
        _admin.Run("INSERT INTO ##wt_players_old (player_id, player_name) VALUES (1, N'old_a'), (2, N'old_b');");
        ASSERT_EQ(_admin.Scalar("SELECT COL_LENGTH('tempdb..##wt_players_old', 'class_id');"), std::nullopt)
            << "옛 표에는 열이 없다";

        _admin.Run(migration);
        EXPECT_EQ(_admin.Scalar("SELECT COUNT(*) FROM ##wt_players_old WHERE class_id = 1;"), 2) << "기존 행 전부 기사";
        _admin.Run(migration);
        EXPECT_EQ(_admin.Scalar("SELECT COUNT(*) FROM ##wt_players_old;"), 2);
        EXPECT_EQ(_admin.Scalar("SELECT COUNT(*) FROM tempdb.sys.check_constraints "
                                "WHERE parent_object_id = OBJECT_ID('tempdb..##wt_players_old');"),
                  1)
            << "CHECK 도 한 번만 붙었다";

        _admin.Run("DROP TABLE ##wt_players_old;");
    }

    // ── 레벨·경험치 ──────────────────────────────────────────────────────────

    constexpr std::string_view kLevelPlayerName = "wt_level";
    constexpr int64_t kLevelRequestedPlayerId = 9'000'000'000'000'000'781;

    class PlayerLevelDbTest : public PlayerClassDbTest
    {
    protected:
        void SetUp() override
        {
            PlayerClassDbTest::SetUp();
            if (IsSkipped() || HasFatalFailure())
            {
                return;
            }
            Core::DbResult resultSets;
            _connection->Execute(
                Core::DbCommand{"dbo.usp_players_upsert",
                                {kLevelRequestedPlayerId, std::string(kLevelPlayerName), std::string("-"), uint8_t{1}}},
                false, &resultSets);
            const auto* const rowValues = Core::FirstRow(resultSets);
            ASSERT_NE(rowValues, nullptr);
            _playerId = Common::PlayerId{Core::GetInt64(*rowValues, 0).value_or(0)};
            ASSERT_NE(_playerId.Value(), 0);
            // 앞 실행이 남긴 값을 지우고 시작한다.
            _connection->Execute(
                Core::DbCommand{"dbo.usp_players_level_update", {_playerId.Value(), uint8_t{1}, int64_t{0}}}, false,
                nullptr);
        }

        [[nodiscard]] PlayerInfo::SPtr Load()
        {
            Core::DbResult loadedResultSets;
            _connection->Execute(Core::DbCommand{"dbo.usp_players_load", {_playerId.Value()}}, false,
                                 &loadedResultSets);
            auto player = std::make_shared<PlayerInfo>(Core::SessionId{1}, nullptr,
                                                       std::chrono::steady_clock::time_point{});
            // Apply 가 만드는 SP 가 이 id 로 나간다
            player->SetPlayerId(_playerId);
            EXPECT_TRUE(player->TryLoadFrom(loadedResultSets))
                << "④ 집합에 level, exp 가 있어야 한다 -- Src/Server/Sql/setup-db.ps1 을 다시 돌렸나";
            return player;
        }

        [[nodiscard]] static Common::Z2WUnitOfWorkStream LevelStream(const Common::LevelInfo next,
                                                                     const Common::LevelInfo prev)
        {
            Common::Z2WUnitOfWorkStream stream{.requestId = 1};
            stream.tasks.push_back(Common::MakeTaskRecord(Common::LevelUpdateTask(next, prev)).value());
            return stream;
        }

        Common::PlayerId _playerId{};
    };

    TEST_F(PlayerLevelDbTest, LevelUpdateTaskIsWrittenAndLoadReadsItBack)
    {
        auto player = Load();
        ASSERT_EQ(player->levelCache.Get(), Common::kStartLevel);

        const auto stream = LevelStream(Common::LevelInfo{.level = 3, .exp = 40}, Common::kStartLevel);
        ASSERT_TRUE(player->IsUnitOfWorkValid(stream));
        std::vector<Core::DbCommand> commands;
        player->ApplyUnitOfWork(stream, commands);
        ASSERT_EQ(commands.size(), 1u);
        EXPECT_EQ(commands[0].procedure, "dbo.usp_players_level_update");
        _connection->Execute(commands, true, nullptr);
        EXPECT_EQ(player->levelCache.Get(), (Common::LevelInfo{.level = 3, .exp = 40})) << "메모리가 먼저 바뀐다";

        const auto reloaded = Load();
        EXPECT_EQ(reloaded->levelCache.Get(), (Common::LevelInfo{.level = 3, .exp = 40}));
        Common::W2ZEnterZone enter{};
        reloaded->OutEnterZone(enter);
        EXPECT_EQ(enter.level, (Common::LevelInfo{.level = 3, .exp = 40})) << "다음 존 입장 패킷에 실린다";

        // 같은 태스크가 또 오면 이전 값이 캐시와 달라 스트림째 버린다.
        EXPECT_FALSE(reloaded->IsUnitOfWorkValid(stream));
    }

    TEST_F(PlayerLevelDbTest, ColumnsDefaultToTheStartLevelAndRejectBadValues)
    {
        EXPECT_EQ(TryAndRollBack(std::format(
                      "INSERT INTO dbo.players (player_id, player_name, password_hash) VALUES ({0}, N'{1}', N'-'); "
                      "SELECT level * 1000 + exp FROM dbo.players WHERE player_id = {0};",
                      kProbePlayerId, kProbePlayerName)),
                  1000)
            << "레벨 1·경험치 0";
        EXPECT_EQ(
            TryAndRollBack(std::format(
                "BEGIN TRY INSERT INTO dbo.players (player_id, player_name, password_hash, level) "
                "VALUES ({}, N'{}', N'-', 0); "
                "SELECT 0; END TRY BEGIN CATCH SELECT ERROR_NUMBER(); END CATCH;",
                kProbePlayerId, kProbePlayerName)),
            kConstraintViolation);
        EXPECT_EQ(
            TryAndRollBack(std::format(
                "BEGIN TRY INSERT INTO dbo.players (player_id, player_name, password_hash, exp) "
                "VALUES ({}, N'{}', N'-', -1); "
                "SELECT 0; END TRY BEGIN CATCH SELECT ERROR_NUMBER(); END CATCH;",
                kProbePlayerId, kProbePlayerName)),
            kConstraintViolation);

        EXPECT_THROW(_connection->Execute(
                         Core::DbCommand{"dbo.usp_players_level_update", {kProbePlayerId, uint8_t{2}, int64_t{5}}},
                         false, nullptr),
                     std::exception)
            << "행이 없으면 오류(로그인 때 이미 있어야 한다)";
    }

    // 두 열은 한 문장이라 다시 돌려도 CHECK 두 개가 한 번만 붙는다.
    TEST_F(PlayerLevelDbTest, MigrationFillsExistingRowsWithLevelOneAndIsRerunnable)
    {
        const auto statement = MigrationStatement("level");
        ASSERT_FALSE(statement.empty());
        auto migration = Retarget(statement, "COL_LENGTH('dbo.players'", "COL_LENGTH('tempdb..##wt_players_lv'");
        migration = Retarget(migration, "ALTER TABLE dbo.players", "ALTER TABLE ##wt_players_lv");
        for (const std::string_view name : {"df_players_level", "ck_players_level", "df_players_exp", "ck_players_exp"})
        {
            migration = Retarget(migration, name, std::format("{}_wt", name));
        }
        ASSERT_EQ(migration.find("dbo.players"), std::string::npos) << "진짜 표를 건드리지 않는다:\n" << migration;

        _admin.Run("IF OBJECT_ID('tempdb..##wt_players_lv') IS NOT NULL DROP TABLE ##wt_players_lv;");
        _admin.Run("CREATE TABLE ##wt_players_lv (player_id BIGINT NOT NULL PRIMARY KEY, "
                   "player_name NVARCHAR(32) NOT NULL, class_id TINYINT NOT NULL);");
        _admin.Run("INSERT INTO ##wt_players_lv (player_id, player_name, class_id) "
                   "VALUES (1, N'old_a', 1), (2, N'old_b', 2);");
        ASSERT_EQ(_admin.Scalar("SELECT COL_LENGTH('tempdb..##wt_players_lv', 'level');"), std::nullopt);

        _admin.Run(migration);
        EXPECT_EQ(_admin.Scalar("SELECT COUNT(*) FROM ##wt_players_lv WHERE level = 1 AND exp = 0;"), 2)
            << "기존 행 전부 레벨 1·경험치 0";
        _admin.Run(migration);
        EXPECT_EQ(_admin.Scalar("SELECT COUNT(*) FROM tempdb.sys.check_constraints "
                                "WHERE parent_object_id = OBJECT_ID('tempdb..##wt_players_lv');"),
                  2)
            << "CHECK 두 개가 한 번만";

        _admin.Run("DROP TABLE ##wt_players_lv;");
    }
}
