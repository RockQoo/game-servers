#pragma once

#include "Server/Core/Src/Db/DbCommand.h"
#include "Server/Core/Src/Db/DbException.h"

namespace Core
{
    // 헤더에 <sql.h>를 끌어들이지 않으려고 핸들을 void*로 들고 해제 몸체는 .cpp에 둔다
    // (SDK 헤더가 퍼지면 컴파일 시간·매크로 충돌이 는다).
    struct OdbcEnvironmentDeleter
    {
        void operator()(void* handle) const noexcept;
    };

    // 연결 핸들은 끊고 나서 해제한다. 연결 전 핸들이면 끊기가 실패할 뿐 해제는 된다.
    struct OdbcConnectionDeleter
    {
        void operator()(void* handle) const noexcept;
    };

    // 전제: DB 레인 스레드 하나가 하나씩 독점한다(DbConnectionPool) -- 그래서 잠금이 없다.
    // 소비자 수 = 커넥션 수(1:1)라 빌리고 반납하는 풀이 필요 없다.
    // SP 규약: 모든 SP 는 RETURN 코드와 첫 파라미터 @is_trans_outside 를 갖고, 이 클래스가 둘을
    // 붙이므로 DbCommand::params 에는 그 뒤 파라미터만 넣는다.
    class DbConnection
    {
    public:
        using UPtr = std::unique_ptr<DbConnection>;

        explicit DbConnection(std::string connectionString);

        DbConnection(const DbConnection&) = delete;
        DbConnection& operator=(const DbConnection&) = delete;

        // shouldUseTransaction 이면 전체가 트랜잭션 하나(UnitOfWork 하나 = 트랜잭션 하나).
        // outResultSets 에는 모든 커맨드의 집합이 실행 순서대로 이어 붙는다(SetAt/FirstRow 로 꺼낸다).
        void Execute(std::span<const DbCommand> commands, const bool shouldUseTransaction,
                     DbResult* outResultSets);

        // 중괄호 목록 → span 변환은 C++26 이라 커맨드 하나짜리를 따로 둔다.
        void Execute(const DbCommand& command, const bool shouldUseTransaction, DbResult* outResultSets)
        {
            Execute(std::span(&command, 1), shouldUseTransaction, outResultSets);
        }

        // 검증 도구용 대량 삽입(ODBC 파라미터 배열). 전제: SP 는 (@is_trans_outside, @value) 두 파라미터만
        // 받는다. 중복 키가 있으면 그 배치가 통째로 실패한다.
        void ExecuteMany(const std::string& procedure, const std::span<const int64_t> values);

        // SQLSTATE 08xxx 를 받은 쪽이 부른다: 죽은 핸들이 살아 보여, 안 버리면 DB 복구 뒤에도 계속 실패한다.
        void Disconnect() noexcept;

        [[nodiscard]] bool IsConnected() const noexcept { return _connection != nullptr; }

    private:
        class TransactionScope;

        void Connect();

        void ExecuteOne(const DbCommand& command, const bool isTransOutside, DbResult* outResultSets);

        void SetAutoCommit(const bool isEnabled);

        const std::string _connectionString;

        // 선언 순서를 바꾸지 않는다: 역순 해제라 연결(뒤 선언)이 먼저 끊기고 환경이 나중에 풀린다.
        std::unique_ptr<void, OdbcEnvironmentDeleter> _environment;
        std::unique_ptr<void, OdbcConnectionDeleter> _connection;
    };
}
