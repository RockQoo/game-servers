#include "pch.h"

#include "Server/Core/Src/Db/DbConnection.h"
#include "Server/Core/Src/Metrics/AllocCounters.h"

#include <sql.h>
#include <sqlext.h>

#pragma comment(lib, "odbc32.lib")

namespace
{
    // SQLGetDiagRecW 진단 문구 버퍼(넘치면 자른다)
    constexpr size_t kDiagMessageChars = 1024;
    // 긴 문자열 열을 나눠 읽는 한 번 크기
    constexpr size_t kTextChunkChars = 512;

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

        const int32_t length =
            MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int32_t>(text.size()), nullptr, 0);
        if (length <= 0)
        {
            return {};
        }

        std::wstring result(static_cast<size_t>(length), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int32_t>(text.size()), result.data(), length);
        return result;
    }

    [[nodiscard]] std::string WideToUtf8(const std::wstring_view text)
    {
        if (text.empty())
        {
            return {};
        }

        const int32_t length = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int32_t>(text.size()),
                                                   nullptr, 0, nullptr, nullptr);
        if (length <= 0)
        {
            return {};
        }

        std::string result(static_cast<size_t>(length), '\0');
        WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int32_t>(text.size()), result.data(), length,
                            nullptr, nullptr);
        return result;
    }

    // 진단 레코드는 첫 번째만 쓴다: 뒤따르는 것은 대개 같은 원인의 부가 설명이다.
    [[nodiscard]] DbException MakeException(const SQLSMALLINT handleType, void* handle, const std::string_view context)
    {
        std::array<SQLWCHAR, SQL_SQLSTATE_SIZE + 1> stateChars{};
        std::array<SQLWCHAR, kDiagMessageChars> messageChars{};
        SQLINTEGER nativeError = 0;
        SQLSMALLINT messageLength = 0;

        const SQLRETURN ret = SQLGetDiagRecW(handleType, handle, 1, stateChars.data(), &nativeError,
                                             messageChars.data(), static_cast<SQLSMALLINT>(messageChars.size()),
                                             &messageLength);
        if (!SQL_SUCCEEDED(ret))
        {
            return DbException("HY000", std::format("{}: 진단 레코드를 읽을 수 없음", context));
        }

        // messageLength 는 잘리기 전 전체 길이라 그대로 쓰면 버퍼 밖을 읽는다. 담긴 만큼으로 자른다.
        const auto copiedLength = std::clamp<size_t>(static_cast<size_t>(std::max<SQLSMALLINT>(messageLength, 0)),
                                                     0, messageChars.size() - 1);
        const auto* const stateText = reinterpret_cast<const wchar_t*>(stateChars.data());
        const auto* const messageText = reinterpret_cast<const wchar_t*>(messageChars.data());
        return DbException(WideToUtf8({stateText, SQL_SQLSTATE_SIZE}),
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

    // 앞 두 물음표는 RETURN 값과 @is_trans_outside -- 모든 SP 가 이 둘을 갖는 규약이라 여기서 붙인다.
    [[nodiscard]] std::wstring MakeCallStatement(const DbCommand& command)
    {
        using namespace std::string_view_literals;
        const auto params = std::views::repeat(",?"sv, command.params.size()) | std::views::join
                          | std::ranges::to<std::string>();
        return Utf8ToWide(std::format("{{? = CALL {}(?{})}}", command.procedure, params));
    }

    // SQL_NO_DATA 만 정상 끝이다. 오류(CATCH 밖 컴파일 오류·심각도 20 이상·끊김)를 끝으로 보면
    // RETURN 값이 초기값 0(성공)으로 읽혀 실패가 성공으로 보고된다.
    [[nodiscard]] bool TryMoveToNextResult(void* statement, const std::string_view procedure)
    {
        const SQLRETURN more = SQLMoreResults(statement);
        if (more == SQL_NO_DATA)
        {
            return false;
        }
        ThrowIfFailed(more, SQL_HANDLE_STMT, statement, std::format("다음 결과 집합 읽기 실패({})", procedure));
        return true;
    }

    using BoundValue = std::variant<SQLBIGINT, SQLCHAR, std::wstring>;

    // 커맨드 인자를 3번부터 바인딩한다. 바인딩한 버퍼는 실행이 끝날 때까지 주소가 그대로여야 한다 --
    // 호출한 쪽이 buffers·indicators 를 실행 뒤까지 들고 있고, reserve 로 재할당을 막는다.
    void BindParameters(void* stmt, const DbCommand& command, std::vector<BoundValue>& buffers,
                        std::vector<SQLLEN>& indicators)
    {
        indicators.assign(command.params.size(), 0);
        buffers.reserve(command.params.size());
        // 부하 지표(켰을 때만): 인자마다 바인딩 칸 하나(문자열은 넓은 문자 사본)
        Core::CountAlloc(Core::EAllocSite::Db, command.params.size());

        for (const auto [index, param] : std::views::enumerate(command.params))
        {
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
                        // 길이를 바이트로 준다(SQL_NTS 아님): 값 안의 NUL 에서 드라이버가 끊으면 DB 값이 달라진다.
                        indicator = static_cast<SQLLEN>(text.size() * sizeof(wchar_t));
                        return SQLBindParameter(stmt, position, SQL_PARAM_INPUT, SQL_C_WCHAR, SQL_WVARCHAR,
                                                text.empty() ? 1 : text.size(), 0, text.data(),
                                                static_cast<SQLLEN>((text.size() + 1) * sizeof(wchar_t)), &indicator);
                    },
                },
                bound);
            ThrowIfFailed(ret, SQL_HANDLE_STMT, stmt, std::format("{}번 파라미터 바인딩 실패", position));
        }
    }

    // 버퍼보다 긴 값은 나눠 오므로 끝까지 반복한다. 한 번만 읽으면 상한(1024자)을 꽉 채운 값부터
    // 끝이 잘리고, 잘림 신호(SQL_SUCCESS_WITH_INFO)도 성공으로 보여 조용히 넘어간다.
    [[nodiscard]] std::string ReadTextColumn(void* statement, const SQLUSMALLINT column)
    {
        std::wstring text;
        for (;;)
        {
            std::array<wchar_t, kTextChunkChars> bufferChars{};
            SQLLEN indicator = 0;
            const SQLRETURN ret = SQLGetData(statement, column, SQL_C_WCHAR, bufferChars.data(),
                                             static_cast<SQLLEN>(bufferChars.size() * sizeof(wchar_t)), &indicator);
            if (ret == SQL_NO_DATA)
            {
                break;
            }
            ThrowIfFailed(ret, SQL_HANDLE_STMT, statement, "문자열 컬럼 읽기 실패");

            if (indicator == SQL_NULL_DATA)
            {
                return {};
            }

            // 길이는 indicator 로 안다(wcslen 아님): 값 안의 NUL 에서 멈추지 않게.
            const size_t capacityChars = bufferChars.size() - 1;
            size_t chunkChars = capacityChars;
            if (indicator != SQL_NO_TOTAL && indicator >= 0)
            {
                chunkChars = std::min(capacityChars, static_cast<size_t>(indicator) / sizeof(wchar_t));
            }
            text.append(bufferChars.data(), chunkChars);

            // WITH_INFO(01004 잘림)면 조각이 더 있다.
            if (ret == SQL_SUCCESS)
            {
                break;
            }
        }
        return WideToUtf8(text);
    }

    // 컬럼 없는 집합(INSERT/UPDATE)은 nullopt -- 빈 집합을 끼우면 호출부 인덱스가 SP 의 SELECT 순서와 어긋난다.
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
        const auto textColumnFlags = columns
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

            DbRow rowValues;
            rowValues.reserve(textColumnFlags.size());
            for (const auto [column, isText] : std::views::zip(columns, textColumnFlags))
            {
                if (isText)
                {
                    rowValues.emplace_back(ReadTextColumn(statement, column));
                    continue;
                }

                SQLBIGINT value = 0;
                SQLLEN indicator = 0;
                ThrowIfFailed(SQLGetData(statement, column, SQL_C_SBIGINT, &value, sizeof(value), &indicator),
                              SQL_HANDLE_STMT, statement, "정수 컬럼 읽기 실패");
                rowValues.emplace_back(indicator == SQL_NULL_DATA ? int64_t{0} : static_cast<int64_t>(value));
            }
            rows.push_back(std::move(rowValues));
        }
        // 부하 지표(켰을 때만): 결과 행 하나 = vector 하나
        Core::CountAlloc(Core::EAllocSite::Db, rows.size());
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

    // Commit 없이 스코프를 벗어나면(예외 포함) 롤백한다.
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
            _isCommitted = true;
            _owner.SetAutoCommit(true);
        }

        ~TransactionScope() noexcept
        {
            if (_isCommitted || !_owner.IsConnected())
            {
                return;
            }

            // 롤백 실패는 삼킨다: 소멸자에서 던지면 원래 실패 원인이 가려진다.
            SQLEndTran(SQL_HANDLE_DBC, _owner._connection.get(), SQL_ROLLBACK);

            // autocommit 복구가 실패하면 꺼진 채 남지 않게 연결을 버린다 -- 다음 Execute 가 새로 연결한다.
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
        bool _isCommitted{false};
    };

    DbConnection::DbConnection(std::string connectionString)
        : _connectionString(std::move(connectionString))
    {
    }

    void DbConnection::Connect()
    {
        Disconnect();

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

    void DbConnection::SetAutoCommit(const bool isEnabled)
    {
        const auto value = isEnabled ? SQL_AUTOCOMMIT_ON : SQL_AUTOCOMMIT_OFF;
        ThrowIfFailed(SQLSetConnectAttr(_connection.get(), SQL_ATTR_AUTOCOMMIT,
                                        reinterpret_cast<SQLPOINTER>(static_cast<intptr_t>(value)), 0),
                      SQL_HANDLE_DBC, _connection.get(), "자동 커밋 설정 실패");
    }

    void DbConnection::Execute(const std::span<const DbCommand> commands, const bool shouldUseTransaction,
                               DbResult* outResultSets)
    {
        if (commands.empty())
        {
            return;
        }

        // ExecuteOne 이 집합을 이어 붙이므로, 재사용된 그릇에 앞 결과가 남으면 인덱스가 밀린다.
        if (outResultSets != nullptr)
        {
            outResultSets->clear();
        }

        // 재연결 전용 스레드가 없다: 이 레인만 이 커넥션을 쓰므로 다음 작업이 재연결하고,
        // 실패하면 그 작업만 버려진다.
        if (!IsConnected())
        {
            Connect();
        }

        if (!shouldUseTransaction)
        {
            for (const auto& command : commands)
            {
                ExecuteOne(command, false, outResultSets);
            }
            return;
        }

        TransactionScope transaction(*this);
        for (const auto& command : commands)
        {
            ExecuteOne(command, true, outResultSets);
        }
        transaction.Commit();
    }

    void DbConnection::ExecuteOne(const DbCommand& command, const bool isTransOutside, DbResult* outResultSets)
    {
        const auto statement = AllocateStatement(_connection.get());
        void* const stmt = statement.get();

        // 1번 = SP RETURN 값(0 성공). 결과 집합을 다 소비해야 채워지므로(ODBC 규약) 끝까지 훑은 뒤 읽는다.
        SQLINTEGER returnValue = 0;
        SQLLEN returnIndicator = 0;
        ThrowIfFailed(SQLBindParameter(stmt, 1, SQL_PARAM_OUTPUT, SQL_C_SLONG, SQL_INTEGER, 0, 0, &returnValue, 0,
                                       &returnIndicator),
                      SQL_HANDLE_STMT, stmt, "RETURN 값 바인딩 실패");

        // 2번 @is_trans_outside: 이미 트랜잭션 안이면 1 -- 아니면 중첩 트랜잭션이 되어 안쪽 COMMIT 이
        // 커밋하지 않는데도 커밋한 것처럼 보인다.
        SQLCHAR transOutside = isTransOutside ? 1 : 0;
        SQLLEN transIndicator = 0;
        ThrowIfFailed(SQLBindParameter(stmt, 2, SQL_PARAM_INPUT, SQL_C_UTINYINT, SQL_TINYINT, 0, 0, &transOutside, 0,
                                       &transIndicator),
                      SQL_HANDLE_STMT, stmt, "@is_trans_outside 바인딩 실패");

        // 바인딩한 버퍼는 실행이 끝날 때까지 주소가 그대로여야 한다 -- 실행 뒤까지 여기서 들고 있는다.
        std::vector<BoundValue> buffers;
        std::vector<SQLLEN> indicators;
        BindParameters(stmt, command, buffers, indicators);

        auto callStatement = MakeCallStatement(command);
        const SQLRETURN executeResult = SQLExecDirectW(stmt, reinterpret_cast<SQLWCHAR*>(callStatement.data()),
                                                       SQL_NTS);

        // SQL_NO_DATA 는 "영향받은 행 0"이라 실패가 아니다(이미 지운 우편 다시 지우기 등).
        if (executeResult != SQL_NO_DATA)
        {
            ThrowIfFailed(executeResult, SQL_HANDLE_STMT, stmt, std::format("SP 실행 실패({})", command.procedure));
        }

        // 집합을 끝까지 읽는다: 첫 집합만 읽으면 뒤 SELECT 의 행이 사라지고, 결과를 안 받는 호출도
        // 끝까지 넘겨야 RETURN 값이 채워진다(ODBC 규약).
        do
        {
            if (outResultSets == nullptr)
            {
                continue;
            }

            // 커맨드가 여러 개면 이어 붙으므로 덮어쓰지 않는다.
            if (auto rows = ReadResultSet(stmt, command.procedure))
            {
                outResultSets->push_back(*std::move(rows));
            }
        } while (TryMoveToNextResult(stmt, command.procedure));

        // 끝까지 갔는데도 RETURN 값이 비어 있으면 SP 가 정상 종료하지 않은 것이다.
        if (returnIndicator == SQL_NULL_DATA)
        {
            throw DbProcedureException(command.procedure, -1);
        }

        // 여기서 던져야 Execute 의 트랜잭션이 롤백한다 -- 삼키면 실패한 작업이 커밋된다.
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

        // 없으면 드라이버가 파라미터 배열을 구조체 배열(row-wise)로 오해한다.
        ThrowIfFailed(
            SQLSetStmtAttr(stmt, SQL_ATTR_PARAM_BIND_TYPE, reinterpret_cast<SQLPOINTER>(SQL_PARAM_BIND_BY_COLUMN), 0),
            SQL_HANDLE_STMT, stmt, "파라미터 바인딩 방식 설정 실패");

        // 이 경로만 RETURN 값을 받지 않는다: 출력 파라미터는 배열의 어느 건 결과인지 말하지 못하므로
        // 배치 하나를 통째 성공·실패 단위로 보고 ODBC 오류만 본다.
        auto callStatement = Utf8ToWide(std::format("{{CALL {}(?,?)}}", procedure));
        ThrowIfFailed(SQLPrepareW(stmt, reinterpret_cast<SQLWCHAR*>(callStatement.data()), SQL_NTS),
                      SQL_HANDLE_STMT, stmt, std::format("SP 준비 실패({})", procedure));

        // 크면 드라이버 버퍼가 커지고 작으면 왕복이 줄지 않는다. 1000 이면 왕복 비용이 사실상 사라진다.
        constexpr size_t kBatchSize = 1000;

        // @is_trans_outside 도 배열이어야 한다: PARAMSET_SIZE 가 N 이면 모든 파라미터에서 N개를 읽는다.
        // 배치마다 트랜잭션으로 묶으므로 값은 전부 1.
        std::vector<SQLCHAR> transOutsides(kBatchSize, 1);
        std::vector<SQLLEN> transIndicators(kBatchSize, 0);
        std::vector<SQLLEN> indicators(kBatchSize, 0);
        ThrowIfFailed(SQLBindParameter(stmt, 1, SQL_PARAM_INPUT, SQL_C_UTINYINT, SQL_TINYINT, 0, 0,
                                       transOutsides.data(), 0, transIndicators.data()),
                      SQL_HANDLE_STMT, stmt, "배치 @is_trans_outside 바인딩 실패");

        // 배치 하나 = 트랜잭션 하나: 안 묶으면 건당 커밋마다 로그를 플러시해 초당 수백 건에서 막힌다(실측 551/초).
        for (const auto batch : values | std::views::chunk(kBatchSize))
        {
            const auto count = std::ranges::size(batch);
            ThrowIfFailed(SQLSetStmtAttr(stmt, SQL_ATTR_PARAMSET_SIZE, reinterpret_cast<SQLPOINTER>(count), 0),
                          SQL_HANDLE_STMT, stmt, "파라미터 배열 크기 설정 실패");

            // ODBC 가 입력에도 non-const 를 요구해 const 를 벗긴다. SQL_PARAM_INPUT 이라 드라이버가 쓰지 않는다.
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
