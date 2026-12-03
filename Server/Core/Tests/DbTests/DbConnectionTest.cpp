#include <gtest/gtest.h>

#include "Server/Core/Src/Db/DbConnection.h"
#include "Server/Core/Src/Db/DbConnectionPool.h"

#include <sql.h>
#include <sqlext.h>

// 실제 SQL Server 에 붙는 테스트. 연결 문자열은 서버와 같은 환경 변수 GAME_SERVERS_DB_CONN, 없으면 로컬 개발용
// 기본값이다. **DB 에 붙지 못하면 건너뛴다(SKIPPED)** -- DB 가 없는 PC 에서도 나머지 테스트는 돈다.
//
// 테스트용 테이블·SP 는 **전역 임시 객체(##)** 로 만든다. 게임 스키마를 건드리지 않고, 만든 세션(아래 fixture 의
// 관리 연결)이 끊기면 SQL Server 가 지운다. SP 는 서버의 SP 와 같은 골격이다: RETURN 코드 + 첫 파라미터
// @is_trans_outside, 밖에서 트랜잭션을 열었으면 자기 트랜잭션을 열지 않는다, CATCH 가 오류를 코드로 바꾼다.
namespace
{
    using namespace Core;

    constexpr std::string_view kDefaultConnectionString =
        "Driver={ODBC Driver 17 for SQL Server};Server=127.0.0.1,1433;Database=game_db;"
        "UID=game_db;PWD=0000;TrustServerCertificate=yes;";

    // SP 가 업무 거절로 돌려주는 코드(잔액 부족 같은 것)를 흉내 낸다.
    constexpr int32_t kRejectCode = 0x51000001;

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

    // 임시 객체를 만들고 쥐고 있는 관리 연결. DbConnection 은 SP 호출만 하므로(임의 SQL 통로가 없다) DDL 은
    // ODBC 로 직접 보낸다.
    class AdminConnection
    {
    public:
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

    // SP 골격. 이름·파라미터·본문만 다르다.
    [[nodiscard]] std::string MakeProcedure(const std::string_view name, const std::string_view params,
                                            const std::string_view body)
    {
        return std::format(R"(CREATE PROCEDURE {}
    @is_trans_outside TINYINT{}
AS
BEGIN
    SET NOCOUNT ON;
    SET XACT_ABORT ON;
    -- 다른 연결이 커밋하지 않은 행을 잡고 있으면 기다리지 않고 실패한다(자동 커밋이 꺼진 채 남은 버그를 멈춤이 아니라 실패로 본다).
    SET LOCK_TIMEOUT 2000;
    DECLARE @ret_val INT = 0;
    BEGIN TRY
        IF @is_trans_outside = 0 BEGIN TRANSACTION;
        {}
        IF @is_trans_outside = 0 COMMIT TRANSACTION;
    END TRY
    BEGIN CATCH
        SET @ret_val = 0xA0000000 + ERROR_NUMBER();
        IF @is_trans_outside = 0 AND XACT_STATE() <> 0 ROLLBACK TRANSACTION;
    END CATCH
    RETURN @ret_val;
END)",
                           name, params, body);
    }

    class DbConnectionTest : public ::testing::Test
    {
    protected:
        static void SetUpTestSuite()
        {
            s_admin = std::make_unique<AdminConnection>();
            if (!s_admin->Open(ConnectionString()))
            {
                s_admin.reset();
                return;
            }

            s_admin->Run("IF OBJECT_ID('tempdb..##core_db_items') IS NOT NULL DROP TABLE ##core_db_items;");
            s_admin->Run("CREATE TABLE ##core_db_items (id BIGINT NOT NULL PRIMARY KEY, name NVARCHAR(4000) NOT NULL, "
                         "kind TINYINT NOT NULL);");
            for (const auto* name : {"##core_db_insert", "##core_db_reject", "##core_db_select", "##core_db_clear",
                                     "##core_db_many"})
            {
                s_admin->Run(std::format("IF OBJECT_ID('tempdb..{0}') IS NOT NULL DROP PROCEDURE {0};", name));
            }
            s_admin->Run(MakeProcedure("##core_db_insert", ", @id BIGINT, @name NVARCHAR(4000), @kind TINYINT",
                                       "INSERT INTO ##core_db_items (id, name, kind) VALUES (@id, @name, @kind);"));
            s_admin->Run(MakeProcedure("##core_db_reject", ", @code INT", "SET @ret_val = @code;"));
            s_admin->Run(MakeProcedure("##core_db_select", "",
                                       "SELECT id, name, kind FROM ##core_db_items ORDER BY id; "
                                       "SELECT COUNT(*) FROM ##core_db_items;"));
            s_admin->Run(MakeProcedure("##core_db_clear", "", "DELETE FROM ##core_db_items;"));
            s_admin->Run(MakeProcedure("##core_db_many", ", @id BIGINT",
                                       "INSERT INTO ##core_db_items (id, name, kind) VALUES (@id, N'', 0);"));
        }

        static void TearDownTestSuite() { s_admin.reset(); }

        void SetUp() override
        {
            if (!s_admin)
            {
                GTEST_SKIP() << "DB 에 연결하지 못해 건너뛴다(GAME_SERVERS_DB_CONN 또는 로컬 game_db)";
            }
            _connection.Execute(DbCommand{"##core_db_clear", {}}, false, nullptr);
        }

        [[nodiscard]] static DbCommand Insert(const int64_t id, std::string name = "item", const uint8_t kind = 1)
        {
            return DbCommand{"##core_db_insert", {id, std::move(name), kind}};
        }

        [[nodiscard]] static DbCommand Reject() { return DbCommand{"##core_db_reject", {int64_t{kRejectCode}}}; }

        // 지금 테이블의 행. 별도 연결로 읽는다 -- 같은 연결로 읽으면 커밋 안 된 자기 행도 보인다.
        [[nodiscard]] static DbResult ReadAll()
        {
            DbConnection reader(ConnectionString());
            DbResult result;
            reader.Execute(DbCommand{"##core_db_select", {}}, false, &result);
            return result;
        }

        [[nodiscard]] static int64_t RowCount() { return GetInt64(*FirstRow(ReadAll(), 1), 0).value_or(-1); }

        static inline std::unique_ptr<AdminConnection> s_admin;
        DbConnection _connection{ConnectionString()};
    };

    TEST_F(DbConnectionTest, ReturnsEveryResultSetOfEveryCommandInOrder)
    {
        _connection.Execute(std::vector{Insert(2, "b"), Insert(1, "a")}, false, nullptr);

        DbResult result;
        _connection.Execute(std::vector{DbCommand{"##core_db_select", {}}, DbCommand{"##core_db_select", {}}}, false,
                            &result);

        ASSERT_EQ(result.size(), 4u) << "SP 하나가 SELECT 두 번 x 커맨드 두 개 = 집합 네 개가 순서대로 이어 붙는다";
        ASSERT_EQ(result[0].size(), 2u);
        EXPECT_EQ(GetInt64(result[0][0], 0), 1);
        EXPECT_EQ(GetString(result[0][0], 1), "a");
        EXPECT_EQ(GetInt64(result[1][0], 0), 2) << "두 번째 집합은 COUNT(*)";
        EXPECT_EQ(result[2], result[0]);
    }

    TEST_F(DbConnectionTest, ReusedResultIsClearedFirst)
    {
        DbResult result{DbResultSet{DbRow{std::string("이전 호출의 찌꺼기")}}};
        _connection.Execute(DbCommand{"##core_db_select", {}}, false, &result);
        ASSERT_EQ(result.size(), 2u);
        EXPECT_TRUE(result[0].empty());
    }

    TEST_F(DbConnectionTest, TransactionRollsBackEarlierCommandsWhenProcedureRejects)
    {
        try
        {
            _connection.Execute(std::vector{Insert(1), Insert(2), Reject()}, true, nullptr);
            FAIL() << "SP 가 0이 아닌 코드를 돌려주면 던져야 한다";
        }
        catch (const DbProcedureException& ex)
        {
            EXPECT_EQ(ex.Procedure(), "##core_db_reject");
            EXPECT_EQ(ex.ReturnValue(), kRejectCode);
        }
        EXPECT_EQ(RowCount(), 0) << "앞의 두 INSERT 까지 같이 되돌려진다";
    }

    TEST_F(DbConnectionTest, WithoutTransactionEarlierCommandsStay)
    {
        EXPECT_THROW(_connection.Execute(std::vector{Insert(1), Reject()}, false, nullptr), DbProcedureException);
        EXPECT_EQ(RowCount(), 1) << "트랜잭션이 없으면 각 SP 가 따로 커밋한다";
    }

    TEST_F(DbConnectionTest, ConstraintViolationInsideTransactionRollsBackEverything)
    {
        // 같은 키를 두 번 넣는다. **밖에서 연 트랜잭션 안이면 SP 의 RETURN 코드가 아니라 ODBC 오류로 온다.**
        // SET XACT_ABORT ON 이 오류 순간 트랜잭션을 "커밋할 수 없음"으로 만들고, SP 는 밖의 트랜잭션이라 롤백하지
        // 않은 채 돌아오므로 SQL Server 가 호출 일괄 끝에서 3998 오류를 내며 직접 롤백한다. 어느 쪽으로 오든
        // 결과(전부 롤백 + 실패 보고)는 같다는 것을 확인한다.
        try
        {
            _connection.Execute(std::vector{Insert(1), Insert(1)}, true, nullptr);
            FAIL() << "중복 키는 실패해야 한다";
        }
        catch (const DbException& ex)
        {
            EXPECT_NE(std::string_view(ex.what()).find("native=3998"), std::string_view::npos) << ex.what();
            EXPECT_FALSE(ex.IsTransient()) << "다시 해도 같은 결과라 재시도 대상이 아니다";
        }
        EXPECT_EQ(RowCount(), 0);

        // 트랜잭션 없이 부르면 SP 가 자기 트랜잭션을 롤백하고 오류를 코드로 바꿔 돌려준다(0xA0000000 + 2627).
        _connection.Execute(Insert(1), false, nullptr);
        try
        {
            _connection.Execute(Insert(1), false, nullptr);
            FAIL() << "중복 키는 실패해야 한다";
        }
        catch (const DbProcedureException& ex)
        {
            EXPECT_EQ(static_cast<uint32_t>(ex.ReturnValue()), 0xA0000000u + 2627u) << "2627 = PK 위반";
        }
        EXPECT_EQ(RowCount(), 1);
    }

    TEST_F(DbConnectionTest, ConnectionCommitsAgainAfterRollback)
    {
        EXPECT_THROW(_connection.Execute(std::vector{Insert(1), Reject()}, true, nullptr), DbProcedureException);

        // 롤백 뒤 자동 커밋이 다시 켜져 있어야 한다. 꺼진 채 남으면 이 INSERT 가 커밋되지 않고 행 잠금을 쥔 채
        // 남아, 다른 연결의 조회가 잠금 대기 시간(2초) 뒤 실패한다.
        _connection.Execute(Insert(5), false, nullptr);
        EXPECT_EQ(RowCount(), 1);

        _connection.Execute(std::vector{Insert(6), Insert(7)}, true, nullptr);
        EXPECT_EQ(RowCount(), 3) << "같은 연결로 다음 트랜잭션도 커밋된다";
    }

    TEST_F(DbConnectionTest, TextRoundTripsKoreanEmbeddedNulAndLongValues)
    {
        std::string withNul = "앞";
        withNul.push_back('\0');
        withNul += "뒤";
        // 읽기 버퍼(511자)보다 길어 여러 조각으로 온다. 우편 본문 상한(1024자)을 넘는 값.
        std::string longText;
        for (int32_t i = 0; i < 1500; ++i)
        {
            longText += (i % 2 == 0) ? "가" : "a";
        }

        _connection.Execute(std::vector{Insert(1, "안녕하세요 우편"), Insert(2, withNul), Insert(3, longText),
                                        Insert(4, "")},
                            false, nullptr);

        const auto result = ReadAll();
        const auto& rows = SetAt(result, 0);
        ASSERT_EQ(rows.size(), 4u);
        EXPECT_EQ(GetString(rows[0], 1), "안녕하세요 우편");
        EXPECT_EQ(GetString(rows[1], 1), withNul) << "중간 NUL 에서 끊기지 않는다";
        EXPECT_EQ(GetString(rows[2], 1), longText) << "버퍼보다 긴 값도 잘리지 않는다";
        EXPECT_EQ(GetString(rows[3], 1), "");
    }

    TEST_F(DbConnectionTest, TinyIntRoundTripsAsInteger)
    {
        _connection.Execute(Insert(1, "x", uint8_t{255}), false, nullptr);
        EXPECT_EQ(GetInt64(*FirstRow(ReadAll()), 2), 255);
    }

    TEST_F(DbConnectionTest, ExecuteManyInsertsEveryValueAcrossBatches)
    {
        // 배치 크기(1000)를 넘겨 마지막 배치가 덜 찬 경우까지 지나게 한다.
        const auto values = std::views::iota(int64_t{1}, int64_t{2501}) | std::ranges::to<std::vector>();
        _connection.ExecuteMany("##core_db_many", values);
        EXPECT_EQ(RowCount(), 2500);
    }

    TEST_F(DbConnectionTest, UnknownProcedureIsOdbcFailureNotRetryable)
    {
        try
        {
            _connection.Execute(DbCommand{"dbo.usp_does_not_exist", {}}, false, nullptr);
            FAIL() << "없는 SP 는 실패해야 한다";
        }
        catch (const DbException& ex)
        {
            EXPECT_FALSE(ex.IsTransient()) << ex.SqlState();
        }
        _connection.Execute(Insert(1), false, nullptr);
        EXPECT_EQ(RowCount(), 1) << "실패한 뒤에도 같은 연결을 계속 쓴다";
    }

    TEST_F(DbConnectionTest, DisconnectThenNextExecuteReconnects)
    {
        _connection.Execute(Insert(1), false, nullptr);
        EXPECT_TRUE(_connection.IsConnected());
        _connection.Disconnect();
        EXPECT_FALSE(_connection.IsConnected());
        _connection.Execute(Insert(2), false, nullptr);
        EXPECT_TRUE(_connection.IsConnected());
        EXPECT_EQ(RowCount(), 2);
    }

    TEST(DbConnectionNoServerTest, ConnectFailureThrowsAndStaysDisconnected)
    {
        // 없는 드라이버 이름이라 즉시 실패한다(없는 서버 주소는 드라이버가 15초를 기다린다).
        DbConnection connection("Driver={No Such ODBC Driver};Server=127.0.0.1;");
        try
        {
            connection.Execute(DbCommand{"dbo.p", {}}, false, nullptr);
            FAIL() << "연결 실패는 던져야 한다";
        }
        catch (const DbException& ex)
        {
            EXPECT_EQ(ex.SqlState(), "IM002") << "IM002 = 드라이버를 찾지 못함";
        }
        EXPECT_FALSE(connection.IsConnected()) << "반쯤 만든 핸들을 남기지 않는다";
    }

    TEST(DbConnectionPoolTest, GivesOneConnectionPerThreadAndPerPool)
    {
        // 연결은 첫 Execute 때 생기므로 DB 가 없어도 돈다.
        DbConnectionPool pool("unused");
        auto& first = pool.ForCurrentThread();
        EXPECT_EQ(&first, &pool.ForCurrentThread()) << "같은 스레드는 같은 커넥션";

        DbConnection* other = nullptr;
        std::jthread([&] { other = &pool.ForCurrentThread(); }).join();
        EXPECT_NE(other, &first) << "다른 스레드는 다른 커넥션";
        EXPECT_EQ(pool.Size(), 2u);

        DbConnectionPool second("unused");
        EXPECT_NE(&second.ForCurrentThread(), &first) << "같은 스레드라도 다른 풀이면 그 풀의 커넥션";
        EXPECT_EQ(second.Size(), 1u);
    }
}
