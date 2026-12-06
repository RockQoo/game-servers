#pragma once

#include "Server/Core/Src/Db/DbCommand.h"
#include "Server/Core/Src/Db/DbException.h"

namespace Core
{
    // ODBC 핸들 해제자. 헤더에 <sql.h>를 끌어들이지 않으려고 핸들을 void*로 들고, 해제 함수의
    // 몸체는 .cpp에 둔다 -- Windows SDK 헤더가 헤더 체인 전체로 퍼지면 다른 번역 단위의 컴파일
    // 시간이 늘고 매크로 충돌 위험이 생긴다.
    struct OdbcEnvironmentDeleter
    {
        void operator()(void* handle) const noexcept;
    };

    // 연결 핸들은 **끊고 나서** 해제한다. 연결 전 핸들이면 끊기가 실패할 뿐 해제는 된다.
    struct OdbcConnectionDeleter
    {
        void operator()(void* handle) const noexcept;
    };

    // ODBC 커넥션 하나. **DB 레인 스레드 하나가 이걸 하나씩 독점한다**(DbConnectionPool 참고).
    //
    // **왜 커넥션 풀이 아니라 스레드당 하나인가**: DB 큐 그룹의 소비자 수와 커넥션 수를 1:1로
    // 맞추는 것이 원칙이다 -- 스레드가 커넥션보다 많으면 커넥션을 기다리며 노는 스레드가 생기고,
    // 적으면 커넥션이 논다. 그래서 "빌리고 반납하는" 풀 자체가 필요 없고, 그 덕에 이 클래스에
    // 락이 하나도 없다.
    //
    // **왜 ODBC인가**: Windows SDK에 들어 있어 패키지 관리자를 도입하지 않아도 되고, 링크는
    // odbc32.lib 하나면 된다(.cpp의 #pragma comment가 건다).
    //
    // **SP 호출 규약**: 모든 SP는 `RETURN 코드`와 첫 파라미터 `@is_trans_outside TINYINT`를
    // 갖는다. 이 클래스가 둘을 일괄로 붙이므로 DbCommand::params에는 그 뒤의 파라미터만 넣는다.
    class DbConnection
    {
    public:
        explicit DbConnection(std::string connectionString);

        DbConnection(const DbConnection&) = delete;
        DbConnection& operator=(const DbConnection&) = delete;

        // 커맨드 목록을 순서대로 실행한다.
        //
        // useTransaction이면 전체를 **하나의 트랜잭션**으로 묶는다 -- UnitOfWork 하나가 곧
        // 트랜잭션 하나라는 경계가 여기서 구현된다. 중간에 실패하면 앞의 것까지 전부 롤백된다.
        //
        // 결과 집합이 있으면 outResult에 담는다(nullptr이면 버린다). **SP 하나가 SELECT를
        // 여러 번 하면 집합도 여러 개**이고, 커맨드가 여러 개면 그것들이 낸 집합이 실행 순서대로
        // 이어 붙는다. 호출부는 DbCommand.h의 SetAt/FirstRow로 꺼낸다.
        //
        // ODBC 실패는 DbException, SP 가 돌려준 오류 코드는 DbProcedureException 으로 던진다.
        // 커넥션이 없으면(처음이거나 Disconnect 뒤) 먼저 연결한다.
        void Execute(std::span<const DbCommand> commands, const bool useTransaction,
                     DbResult* outResult);

        // 커맨드 하나. `{DbCommand{...}}` 처럼 중괄호로 바로 넘기는 호출을 받는다 -- span 은
        // 중괄호 목록에서 만들어지지 않는다(C++26 부터).
        void Execute(const DbCommand& command, const bool useTransaction, DbResult* outResult)
        {
            Execute(std::span(&command, 1), useTransaction, outResult);
        }

        // 같은 SP를 int64 파라미터 하나씩 바꿔가며 **한 번의 왕복으로 여러 번** 실행한다
        // (ODBC 파라미터 배열). 수백만 건을 넣어야 하는 검증 도구용 경로다 -- 한 건씩 보내면
        // 네트워크 왕복이 건수만큼 생겨서 측정하려는 대상(삽입 성능)이 왕복 지연에 묻힌다.
        //
        // 이 경로의 SP는 `(@is_trans_outside, @value)` 두 파라미터만 받는다.
        // 중복 키가 있으면 그 배치가 통째로 실패하는데, 검증 도구 입장에서는 그게 곧 결과다.
        void ExecuteMany(const std::string& procedure, const std::span<const int64_t> values);

        // 연결을 버린다. 다음 Execute 가 새로 연결한다. **연결이 죽었다는 오류(SQLSTATE 08xxx)를
        // 받은 쪽이 부른다** -- 핸들은 살아 있는 것처럼 남아 있어서, 버리지 않으면 DB 가 복구된 뒤에도
        // 이 레인은 죽은 핸들로 계속 실패한다.
        void Disconnect() noexcept;

        [[nodiscard]] bool IsConnected() const noexcept { return _connection != nullptr; }

    private:
        // 자동 커밋을 끄고 트랜잭션을 연다. Commit하지 않고 스코프를 벗어나면 롤백한다(.cpp).
        class TransactionScope;

        void Connect();

        // 커맨드 하나를 실행하고, 결과 집합이 있으면 읽어 붙인다.
        //
        // isTransOutside는 SP의 @is_trans_outside로 그대로 넘어간다 -- 이 커넥션이 이미
        // 트랜잭션 안이면(useTransaction 경로) SP가 자기 트랜잭션을 열지 않아야 한다.
        void ExecuteOne(const DbCommand& command, const bool isTransOutside, DbResult* outResult);

        void SetAutoCommit(const bool enabled);

        const std::string _connectionString;

        // **선언 순서가 해제 순서를 정한다.** 연결이 먼저 끊기고(뒤에 선언) 환경이 나중에 풀린다.
        std::unique_ptr<void, OdbcEnvironmentDeleter> _environment;
        std::unique_ptr<void, OdbcConnectionDeleter> _connection;
    };
}
