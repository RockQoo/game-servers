#include "pch.h"

#include "Server/Core/Src/Db/DbConnection.h"
#include "Server/Core/Src/Metrics/AllocCounters.h"

#include <sql.h>
#include <sqlext.h>

#pragma comment(lib, "odbc32.lib")

namespace
{
    using Core::DbCommand;
    using Core::DbException;
    using Core::DbProcedureException;
    using Core::DbResult;
    using Core::DbResultSet;
    using Core::DbRow;

    struct OdbcStatementDeleter
    {
        void operator()(void* handle) const noexcept { SQLFreeHandle(SQL_HANDLE_STMT, handle); }
    };
    using StatementHandle = std::unique_ptr<void, OdbcStatementDeleter>;

    // std::visit 에 람다 여러 개를 한 번에 넘기는 흔한 도우미.
    template <typename... Ts>
    struct Overloaded : Ts...
    {
        using Ts::operator()...;
    };

    // UTF-8 <-> UTF-16 변환. NVARCHAR 컬럼에 한글이 들어가므로 ODBC의 W 계열 API만 쓴다
    // (A 계열은 프로세스 ANSI 코드페이지를 타서 CP949 환경에서 한글이 깨진다).
    [[nodiscard]] std::wstring Utf8ToWide(const std::string_view text)
    {
        if (text.empty())
        {
            return {};
        }

        const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
        if (length <= 0)
        {
            return {};
        }

        std::wstring result(static_cast<size_t>(length), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), length);
        return result;
    }

    [[nodiscard]] std::string WideToUtf8(const std::wstring_view text)
    {
        if (text.empty())
        {
            return {};
        }

        const int length = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                               nullptr, 0, nullptr, nullptr);
        if (length <= 0)
        {
            return {};
        }

        std::string result(static_cast<size_t>(length), '\0');
        WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), length,
                            nullptr, nullptr);
        return result;
    }

    // 드라이버가 남긴 진단 레코드에서 SQLSTATE와 메시지를 꺼낸다. 여러 개면 첫 번째만 쓴다 --
    // 뒤따르는 것들은 대개 같은 원인의 부가 설명이라 로그를 길게만 만든다.
    [[nodiscard]] DbException MakeException(const SQLSMALLINT handleType, void* handle, const std::string_view context)
    {
        std::array<SQLWCHAR, 6> state{};
        std::array<SQLWCHAR, 1024> message{};
        SQLINTEGER nativeError = 0;
        SQLSMALLINT messageLength = 0;

        const SQLRETURN ret = SQLGetDiagRecW(handleType, handle, 1, state.data(), &nativeError, message.data(),
                                             static_cast<SQLSMALLINT>(message.size()), &messageLength);
        if (!SQL_SUCCEEDED(ret))
        {
            return DbException("HY000", std::format("{}: 진단 레코드를 읽을 수 없음", context));
        }

        // **messageLength 는 잘리기 전 전체 길이다.** 메시지가 버퍼보다 길면(SQL_SUCCESS_WITH_INFO)
        // 그대로 쓰는 순간 버퍼 밖을 읽는다. 버퍼에 실제로 담긴 만큼(종료 문자 제외)으로 자른다.
        const auto copiedLength = std::clamp<size_t>(static_cast<size_t>(std::max<SQLSMALLINT>(messageLength, 0)),
                                                     0, message.size() - 1);
        const auto* const stateText = reinterpret_cast<const wchar_t*>(state.data());
        const auto* const messageText = reinterpret_cast<const wchar_t*>(message.data());
        return DbException(WideToUtf8({stateText, 5}),
                           std::format("{}: {} (native={})", context, WideToUtf8({messageText, copiedLength}),
                                       nativeError));
    }

    void ThrowIfFailed(const SQLRETURN ret, const SQLSMALLINT handleType, void* handle, const std::string_view context)
    {
        if (!SQL_SUCCEEDED(ret))
        {
            throw MakeException(handleType, handle, context);
        }
    }

    [[nodiscard]] StatementHandle AllocateStatement(void* connection)
    {
        StatementHandle statement;
        ThrowIfFailed(SQLAllocHandle(SQL_HANDLE_STMT, connection, std::out_ptr(statement)),
                      SQL_HANDLE_DBC, connection, "구문 핸들 할당 실패");
        return statement;
    }

    // `{? = CALL dbo.p(?,?,?)}` 를 만든다. ODBC 표준 escape 문법이라 드라이버가 자기 방언(T-SQL의
    // EXEC)으로 바꿔준다. 맨 앞 물음표가 SP의 RETURN 값을 받는 자리이고, 그다음 물음표가
    // @is_trans_outside다 -- 모든 SP가 이 둘을 갖는다는 것이 규약이라 여기서 일괄로 붙인다.
    [[nodiscard]] std::wstring MakeCallStatement(const DbCommand& command)
    {
        using namespace std::string_view_literals;
        const auto params = std::views::repeat(",?"sv, command.params.size()) | std::views::join
                          | std::ranges::to<std::string>();
        return Utf8ToWide(std::format("{{? = CALL {}(?{})}}", command.procedure, params));
    }

    // **SQL_NO_DATA 만 정상 끝이다.** 다음 집합으로 넘어가다 난 오류(SP의 CATCH가 못 잡는 컴파일
    // 오류, 심각도 20 이상, 연결 끊김)를 끝으로 취급하면 RETURN 값이 채워지지 않은 채 초기값
    // 0(=성공)으로 읽혀, 실패한 작업이 성공으로 보고된다.
    [[nodiscard]] bool MoveToNextResult(void* statement, const std::string_view procedure)
    {
        const SQLRETURN more = SQLMoreResults(statement);
        if (more == SQL_NO_DATA)
        {
            return false;
        }
        ThrowIfFailed(more, SQL_HANDLE_STMT, statement, std::format("다음 결과 집합 읽기 실패({})", procedure));
        return true;
    }

    // 문자열 컬럼 하나를 읽는다. NULL 이면 빈 문자열.
    //
    // **버퍼보다 긴 값은 여러 번에 나눠 온다.** 한 번만 읽으면 종료 문자 자리 때문에 우편 본문
    // 상한(1024자)을 꽉 채운 값부터 끝이 잘리고, 잘렸다는 신호(SQL_SUCCESS_WITH_INFO)도 성공으로
    // 보여 조용히 넘어간다.
    [[nodiscard]] std::string ReadTextColumn(void* statement, const SQLUSMALLINT column)
    {
        std::wstring text;
        for (;;)
        {
            std::array<wchar_t, 512> buffer{};
            SQLLEN indicator = 0;
            const SQLRETURN ret = SQLGetData(statement, column, SQL_C_WCHAR, buffer.data(),
                                             static_cast<SQLLEN>(buffer.size() * sizeof(wchar_t)), &indicator);
            if (ret == SQL_NO_DATA)
            {
                break;
            }
            ThrowIfFailed(ret, SQL_HANDLE_STMT, statement, "문자열 컬럼 읽기 실패");

            if (indicator == SQL_NULL_DATA)
            {
                return {};
            }

            // **담긴 길이는 indicator 로 안다(wcslen 아님).** 값 안의 NUL 에서 멈추지 않게. 전체
            // 길이를 모르거나(SQL_NO_TOTAL) 버퍼보다 길면 버퍼가 꽉 찬 것이다.
            const size_t capacityChars = buffer.size() - 1;
            size_t chunkChars = capacityChars;
            if (indicator != SQL_NO_TOTAL && indicator >= 0)
            {
                chunkChars = std::min(capacityChars, static_cast<size_t>(indicator) / sizeof(wchar_t));
            }
            text.append(buffer.data(), chunkChars);

            // SQL_SUCCESS 면 이번이 마지막 조각이다. WITH_INFO(01004 잘림)면 더 있다.
            if (ret == SQL_SUCCESS)
            {
                break;
            }
        }
        return WideToUtf8(text);
    }

    // 현재 결과 집합의 행을 전부 읽는다. 컬럼이 없는 집합(INSERT/UPDATE가 낸 것)이면 nullopt --
    // 빈 집합을 끼워 넣으면 호출부의 인덱스가 SP의 SELECT 순서와 어긋난다.
    [[nodiscard]] std::optional<DbResultSet> ReadResultSet(void* statement, const std::string_view procedure)
    {
        SQLSMALLINT columnCount = 0;
        ThrowIfFailed(SQLNumResultCols(statement, &columnCount), SQL_HANDLE_STMT, statement, "결과 컬럼 수 조회 실패");
        if (columnCount <= 0)
        {
            return std::nullopt;
        }

        // 컬럼 타입을 집합마다 한 번만 확인한다. 행마다 확인하면 컬럼 수만큼 왕복이 는다.
        const auto columns = std::views::iota(SQLUSMALLINT{1}, static_cast<SQLUSMALLINT>(columnCount + 1));
        const auto isTextColumn = columns
            | std::views::transform([statement](const SQLUSMALLINT column)
              {
                  SQLSMALLINT dataType = 0;
                  ThrowIfFailed(SQLDescribeColW(statement, column, nullptr, 0, nullptr, &dataType, nullptr, nullptr,
                                                nullptr),
                                SQL_HANDLE_STMT, statement, "결과 컬럼 정보 조회 실패");
                  return dataType != SQL_BIGINT && dataType != SQL_INTEGER && dataType != SQL_SMALLINT
                      && dataType != SQL_TINYINT;
              })
            | std::ranges::to<std::vector>();

        DbResultSet rows;
        for (;;)
        {
            // 행을 읽다 난 오류도 "행 끝"으로 삼키지 않는다 -- 결과가 잘린 채 성공이 된다.
            const SQLRETURN fetchResult = SQLFetch(statement);
            if (fetchResult == SQL_NO_DATA)
            {
                break;
            }
            ThrowIfFailed(fetchResult, SQL_HANDLE_STMT, statement, std::format("결과 행 읽기 실패({})", procedure));

            DbRow row;
            row.reserve(isTextColumn.size());
            for (const auto [column, isText] : std::views::zip(columns, isTextColumn))
            {
                if (isText)
                {
                    row.emplace_back(ReadTextColumn(statement, column));
                    continue;
                }

                SQLBIGINT value = 0;
                SQLLEN indicator = 0;
                ThrowIfFailed(SQLGetData(statement, column, SQL_C_SBIGINT, &value, sizeof(value), &indicator),
                              SQL_HANDLE_STMT, statement, "정수 컬럼 읽기 실패");
                row.emplace_back(indicator == SQL_NULL_DATA ? int64_t{0} : static_cast<int64_t>(value));
            }
            rows.push_back(std::move(row));
        }
        Core::CountAlloc(Core::EAllocSite::Db, rows.size());   // 부하 지표(켰을 때만): 결과 행 하나 = vector 하나
        return rows;
    }
}

namespace Core
{
    void OdbcEnvironmentDeleter::operator()(void* handle) const noexcept
    {
        SQLFreeHandle(SQL_HANDLE_ENV, handle);
    }

    void OdbcConnectionDeleter::operator()(void* handle) const noexcept
    {
        SQLDisconnect(handle);
        SQLFreeHandle(SQL_HANDLE_DBC, handle);
    }

    // 트랜잭션 하나의 경계. 만들면 자동 커밋이 꺼지고, Commit 없이 스코프를 벗어나면(예외 포함)
    // 롤백한다. try/catch 를 Execute 와 ExecuteMany 에 각각 쓰던 것을 한 곳으로 모았다.
    class DbConnection::TransactionScope
    {
    public:
        explicit TransactionScope(DbConnection& owner)
            : _owner(owner)
        {
            _owner.SetAutoCommit(false);
        }

        TransactionScope(const TransactionScope&) = delete;
        TransactionScope& operator=(const TransactionScope&) = delete;

        void Commit()
        {
            ThrowIfFailed(SQLEndTran(SQL_HANDLE_DBC, _owner._connection.get(), SQL_COMMIT),
                          SQL_HANDLE_DBC, _owner._connection.get(), "커밋 실패");
            _committed = true;
            _owner.SetAutoCommit(true);
        }

        ~TransactionScope() noexcept
        {
            if (_committed || !_owner.IsConnected())
            {
                return;
            }

            // 롤백 자체가 실패하는 상황(커넥션이 이미 끊김 등)에서는 할 수 있는 일이 없다.
            // 소멸자에서 던지면 원래 실패 원인이 가려지므로 삼킨다.
            SQLEndTran(SQL_HANDLE_DBC, _owner._connection.get(), SQL_ROLLBACK);

            // autocommit 복구도 실패할 수 있다(연결이 반쯤 죽은 경우). autocommit 이 꺼진 채 이 레인의
            // 커넥션으로 남지 않게 연결을 버린다 -- 다음 Execute 가 새로 연결한다.
            try
            {
                _owner.SetAutoCommit(true);
            }
            catch (...)
            {
                _owner.Disconnect();
            }
        }

    private:
        DbConnection& _owner;
        bool _committed{false};
    };

    DbConnection::DbConnection(std::string connectionString)
        : _connectionString(std::move(connectionString))
    {
    }

    void DbConnection::Connect()
    {
        Disconnect();

        // 핸들은 받는 즉시 unique_ptr 이 쥔다(std::out_ptr). 중간에 던져도 해제가 빠지지 않는다.
        std::unique_ptr<void, OdbcEnvironmentDeleter> environment;
        ThrowIfFailed(SQLAllocHandle(SQL_HANDLE_ENV, SQL_NULL_HANDLE, std::out_ptr(environment)),
                      SQL_HANDLE_ENV, nullptr, "ODBC 환경 핸들 할당 실패");

        // ODBC3를 선언하지 않으면 드라이버가 2.x 호환 모드로 동작해 W 계열 API 일부가 막힌다.
        ThrowIfFailed(SQLSetEnvAttr(environment.get(), SQL_ATTR_ODBC_VERSION,
                                    reinterpret_cast<SQLPOINTER>(SQL_OV_ODBC3), 0),
                      SQL_HANDLE_ENV, environment.get(), "ODBC 버전 설정 실패");

        std::unique_ptr<void, OdbcConnectionDeleter> connection;
        ThrowIfFailed(SQLAllocHandle(SQL_HANDLE_DBC, environment.get(), std::out_ptr(connection)),
                      SQL_HANDLE_ENV, environment.get(), "ODBC 커넥션 핸들 할당 실패");

        auto wideConnectionString = Utf8ToWide(_connectionString);
        ThrowIfFailed(SQLDriverConnectW(connection.get(), nullptr,
                                        reinterpret_cast<SQLWCHAR*>(wideConnectionString.data()), SQL_NTS, nullptr, 0,
                                        nullptr, SQL_DRIVER_NOPROMPT),
                      SQL_HANDLE_DBC, connection.get(), "DB 연결 실패");

        _environment = std::move(environment);
        _connection = std::move(connection);
    }

    void DbConnection::Disconnect() noexcept
    {
        _connection.reset();
        _environment.reset();
    }

    void DbConnection::SetAutoCommit(const bool enabled)
    {
        const auto value = enabled ? SQL_AUTOCOMMIT_ON : SQL_AUTOCOMMIT_OFF;
        ThrowIfFailed(SQLSetConnectAttr(_connection.get(), SQL_ATTR_AUTOCOMMIT,
                                        reinterpret_cast<SQLPOINTER>(static_cast<intptr_t>(value)), 0),
                      SQL_HANDLE_DBC, _connection.get(), "자동 커밋 설정 실패");
    }

    void DbConnection::Execute(const std::span<const DbCommand> commands, const bool useTransaction,
                               DbResult* outResult)
    {
        if (commands.empty())
        {
            return;
        }

        // 넘겨받은 그릇을 비우고 시작한다. ExecuteOne이 집합을 이어 붙이므로, 재사용된 그릇에 앞
        // 호출의 결과가 남아 있으면 인덱스가 통째로 밀린다.
        if (outResult != nullptr)
        {
            outResult->clear();
        }

        // 커넥션이 없거나 이전 작업에서 끊긴 상태면 여기서 다시 연결한다. 재연결 전용 스레드를
        // 두지 않는 이유는 이 레인이 어차피 자기 커넥션만 쓰기 때문이다 -- 다음 작업이 오면
        // 그 작업이 재연결하고, 실패하면 그 작업만 버려진다.
        if (!IsConnected())
        {
            Connect();
        }

        if (!useTransaction)
        {
            for (const auto& command : commands)
            {
                ExecuteOne(command, false, outResult);
            }
            return;
        }

        TransactionScope transaction(*this);
        for (const auto& command : commands)
        {
            ExecuteOne(command, true, outResult);
        }
        transaction.Commit();
    }

    void DbConnection::ExecuteOne(const DbCommand& command, const bool isTransOutside, DbResult* outResult)
    {
        const auto statement = AllocateStatement(_connection.get());
        void* const stmt = statement.get();

        // 1번은 SP의 RETURN 값(출력). 0이 성공이고, 그 외는 SP가 정한 에러 코드다.
        // **결과 집합을 전부 소비하기 전에는 이 버퍼가 채워지지 않는다**(ODBC 규약) --
        // 그래서 아래에서 끝까지 훑은 뒤에 값을 읽는다.
        SQLINTEGER returnValue = 0;
        SQLLEN returnIndicator = 0;
        ThrowIfFailed(SQLBindParameter(stmt, 1, SQL_PARAM_OUTPUT, SQL_C_SLONG, SQL_INTEGER, 0, 0, &returnValue, 0,
                                       &returnIndicator),
                      SQL_HANDLE_STMT, stmt, "RETURN 값 바인딩 실패");

        // 2번은 @is_trans_outside. 이 커넥션이 이미 트랜잭션 안이면 1을 넘겨 SP가 자기
        // 트랜잭션을 열지 않게 한다 -- 안 그러면 중첩 트랜잭션이 되고, 안쪽 COMMIT이
        // 실제로 커밋하지 않는데도 커밋한 것처럼 보인다.
        SQLCHAR transOutside = isTransOutside ? 1 : 0;
        SQLLEN transIndicator = 0;
        ThrowIfFailed(SQLBindParameter(stmt, 2, SQL_PARAM_INPUT, SQL_C_UTINYINT, SQL_TINYINT, 0, 0, &transOutside, 0,
                                       &transIndicator),
                      SQL_HANDLE_STMT, stmt, "@is_trans_outside 바인딩 실패");

        // 바인딩한 버퍼는 실행이 끝날 때까지 **주소가 그대로여야** 한다. reserve 로 재할당을 막는다
        // (vector 가 커지면 원소 주소가 바뀐다). 값 종류별로 vector 를 나누지 않고 variant 하나로 든다.
        using BoundValue = std::variant<SQLBIGINT, SQLCHAR, std::wstring>;
        std::vector<BoundValue> buffers;
        std::vector<SQLLEN> indicators(command.params.size(), 0);
        buffers.reserve(command.params.size());
        CountAlloc(EAllocSite::Db, command.params.size());   // 부하 지표(켰을 때만): 인자마다 바인딩 칸 하나(문자열은 넓은 문자 사본)

        for (const auto [index, param] : std::views::enumerate(command.params))
        {
            // 1번(RETURN)과 2번(@is_trans_outside)을 건너뛴 자리부터가 커맨드 파라미터다.
            const auto position = static_cast<SQLUSMALLINT>(index + 3);
            auto& indicator = indicators[static_cast<size_t>(index)];

            auto& bound = buffers.emplace_back(std::visit(
                Overloaded{
                    [](const int64_t value) -> BoundValue { return static_cast<SQLBIGINT>(value); },
                    [](const uint8_t value) -> BoundValue { return static_cast<SQLCHAR>(value); },
                    [](const std::string& value) -> BoundValue { return Utf8ToWide(value); },
                },
                param));

            const SQLRETURN ret = std::visit(
                Overloaded{
                    [&](SQLBIGINT& value)
                    {
                        return SQLBindParameter(stmt, position, SQL_PARAM_INPUT, SQL_C_SBIGINT, SQL_BIGINT, 0, 0,
                                                &value, 0, &indicator);
                    },
                    [&](SQLCHAR& value)
                    {
                        return SQLBindParameter(stmt, position, SQL_PARAM_INPUT, SQL_C_UTINYINT, SQL_TINYINT, 0, 0,
                                                &value, 0, &indicator);
                    },
                    [&](std::wstring& text)
                    {
                        // **길이를 바이트로 준다(SQL_NTS 아님).** 패킷 문자열은 길이 기반이라 중간에 NUL 이
                        // 올 수 있는데, SQL_NTS 면 드라이버가 거기서 끊어 메모리와 DB 의 값이 달라진다.
                        indicator = static_cast<SQLLEN>(text.size() * sizeof(wchar_t));
                        return SQLBindParameter(stmt, position, SQL_PARAM_INPUT, SQL_C_WCHAR, SQL_WVARCHAR,
                                                text.empty() ? 1 : text.size(), 0, text.data(),
                                                static_cast<SQLLEN>((text.size() + 1) * sizeof(wchar_t)), &indicator);
                    },
                },
                bound);
            ThrowIfFailed(ret, SQL_HANDLE_STMT, stmt, std::format("{}번 파라미터 바인딩 실패", position));
        }

        auto callStatement = MakeCallStatement(command);
        const SQLRETURN executeResult = SQLExecDirectW(stmt, reinterpret_cast<SQLWCHAR*>(callStatement.data()), SQL_NTS);

        // SQL_NO_DATA는 "영향받은 행이 0"이라는 뜻이라 실패가 아니다(이미 지워진 우편을 다시
        // 지우는 경우 등). 그 판정은 콘텐츠가 아니라 여기서 흡수한다.
        if (executeResult != SQL_NO_DATA)
        {
            ThrowIfFailed(executeResult, SQL_HANDLE_STMT, stmt, std::format("SP 실행 실패({})", command.procedure));
        }

        // **결과 집합을 하나씩 끝까지 읽는다.** SP가 SELECT를 여러 번 하면 집합도 여러 개이고, 첫
        // 집합만 읽고 나머지를 버리면 두 번째 SELECT의 행이 조용히 사라진다. 결과를 받지 않는
        // 호출이어도 **끝까지 넘겨야 RETURN 값이 채워진다**(ODBC 규약).
        do
        {
            if (outResult == nullptr)
            {
                continue;
            }

            // **커맨드가 여러 개면 이어 붙는다.** outResult를 덮어쓰지 않는 이유가 그것이다.
            if (auto rows = ReadResultSet(stmt, command.procedure))
            {
                outResult->push_back(*std::move(rows));
            }
        } while (MoveToNextResult(stmt, command.procedure));

        // 끝까지 갔는데도 RETURN 값이 비어 있으면 SP 가 정상 종료하지 않은 것이다.
        if (returnIndicator == SQL_NULL_DATA)
        {
            throw DbProcedureException(command.procedure, -1);
        }

        // 여기서 던져야 Execute의 트랜잭션 경로가 롤백을 태운다 -- 삼키면 실패한 작업이
        // 그대로 커밋된다. 업무 거절(잔액 부족 등)과 SP 내부 예외를 코드로 구분한다.
        if (returnValue != 0)
        {
            throw DbProcedureException(command.procedure, static_cast<int32_t>(returnValue));
        }
    }

    void DbConnection::ExecuteMany(const std::string& procedure, const std::span<const int64_t> values)
    {
        if (values.empty())
        {
            return;
        }

        if (!IsConnected())
        {
            Connect();
        }

        const auto statement = AllocateStatement(_connection.get());
        void* const stmt = statement.get();

        // 파라미터 배열의 한 칸이 SQLBIGINT라는 걸 드라이버에 알려준다. 이게 없으면 드라이버가
        // 구조체 배열(row-wise)로 오해한다.
        ThrowIfFailed(SQLSetStmtAttr(stmt, SQL_ATTR_PARAM_BIND_TYPE, reinterpret_cast<SQLPOINTER>(SQL_PARAM_BIND_BY_COLUMN), 0),
                      SQL_HANDLE_STMT, stmt, "파라미터 바인딩 방식 설정 실패");

        // **이 경로만 RETURN 값을 받지 않는다.** 파라미터 배열은 한 번의 실행에 수천 건을
        // 밀어넣는데, 출력 파라미터는 그중 어느 건의 결과인지 말해주지 못한다. 배치 하나가
        // 통째로 성공하거나 통째로 실패하는 것이 여기서는 맞는 단위라 ODBC 오류만 본다.
        auto callStatement = Utf8ToWide(std::format("{{CALL {}(?,?)}}", procedure));
        ThrowIfFailed(SQLPrepareW(stmt, reinterpret_cast<SQLWCHAR*>(callStatement.data()), SQL_NTS),
                      SQL_HANDLE_STMT, stmt, std::format("SP 준비 실패({})", procedure));

        // 한 번에 보낼 개수. 너무 크면 드라이버가 잡는 버퍼가 커지고, 너무 작으면 왕복이
        // 줄지 않는다. 1000 정도면 왕복 비용이 사실상 사라진다.
        constexpr size_t kBatchSize = 1000;

        // @is_trans_outside 도 배열이어야 한다 -- PARAMSET_SIZE 가 N이면 드라이버는 모든
        // 파라미터에서 N개를 읽는다. 배치마다 트랜잭션으로 묶으므로 값은 전부 1이다.
        std::vector<SQLCHAR> transOutsides(kBatchSize, 1);
        std::vector<SQLLEN> transIndicators(kBatchSize, 0);
        std::vector<SQLLEN> indicators(kBatchSize, 0);
        ThrowIfFailed(SQLBindParameter(stmt, 1, SQL_PARAM_INPUT, SQL_C_UTINYINT, SQL_TINYINT, 0, 0,
                                       transOutsides.data(), 0, transIndicators.data()),
                      SQL_HANDLE_STMT, stmt, "배치 @is_trans_outside 바인딩 실패");

        // **배치 하나를 트랜잭션 하나로 묶는다.** 묶지 않으면 건당 커밋이 되고, 커밋마다 트랜잭션
        // 로그를 디스크에 플러시하므로 파라미터 배열로 왕복을 줄여도 초당 수백 건에서 막힌다(실측 551/초).
        for (const auto batch : values | std::views::chunk(kBatchSize))
        {
            const auto count = std::ranges::size(batch);
            ThrowIfFailed(SQLSetStmtAttr(stmt, SQL_ATTR_PARAMSET_SIZE, reinterpret_cast<SQLPOINTER>(count), 0),
                          SQL_HANDLE_STMT, stmt, "파라미터 배열 크기 설정 실패");

            // const를 벗기는 건 ODBC가 입력 파라미터에도 non-const 포인터를 요구하기 때문이다.
            // 이 경로는 SQL_PARAM_INPUT이라 드라이버가 버퍼를 쓰지 않는다.
            auto* const buffer = const_cast<int64_t*>(std::ranges::data(batch));
            ThrowIfFailed(SQLBindParameter(stmt, 2, SQL_PARAM_INPUT, SQL_C_SBIGINT, SQL_BIGINT, 0, 0, buffer, 0,
                                           indicators.data()),
                          SQL_HANDLE_STMT, stmt, "배치 파라미터 바인딩 실패");

            TransactionScope transaction(*this);
            if (const SQLRETURN ret = SQLExecute(stmt); ret != SQL_NO_DATA)
            {
                ThrowIfFailed(ret, SQL_HANDLE_STMT, stmt, std::format("배치 SP 실행 실패({})", procedure));
            }
            transaction.Commit();
        }
    }
}
