#pragma once

namespace Core
{
    // ODBC 수준 실패. SP 가 코드로 알리는 실패(DbProcedureException)와 나눈 이유: 이쪽은 재연결로
    // 살아날 수 있고 SP 코드는 다시 해도 같다. 종류는 SQLSTATE 로 가린다(메시지는 드라이버·로캘마다 다름).
    class DbException : public std::runtime_error
    {
    public:
        DbException(std::string sqlState, const std::string& message)
            : std::runtime_error(message)
            , _sqlState(std::move(sqlState))
        {
        }

        [[nodiscard]] const std::string& SqlState() const noexcept { return _sqlState; }

        // 받은 쪽이 DbConnection::Disconnect 로 버려야 한다(죽은 핸들이 살아 보인다).
        [[nodiscard]] bool IsConnectionLost() const noexcept { return _sqlState.starts_with("08"); }

        // 다시 해도 안전하다: 트랜잭션이 통째로 롤백된 뒤라 반쯤 적용된 채 두 번 쓰이지 않는다.
        [[nodiscard]] bool IsTransient() const noexcept
        {
            return IsConnectionLost() || _sqlState == "40001" || _sqlState == "HYT00";
        }

    private:
        std::string _sqlState;
    };

    // SP RETURN 의 0 아닌 코드. 의미 해석은 콘텐츠 몫이다(Core 는 콘텐츠를 모른다).
    // 예외인 이유: 던져야 트랜잭션이 롤백한다 -- 반환값이면 검사를 빠뜨렸을 때 실패가 커밋된다.
    class DbProcedureException : public std::runtime_error
    {
    public:
        DbProcedureException(std::string procedure, const int32_t returnValue)
            : std::runtime_error(std::format("SP가 에러 코드를 반환했다({}, {:#x})", procedure,
                                             static_cast<uint32_t>(returnValue)))
            , _procedure(std::move(procedure))
            , _returnValue(returnValue)
        {
        }

        [[nodiscard]] const std::string& Procedure() const noexcept { return _procedure; }
        [[nodiscard]] int32_t ReturnValue() const noexcept { return _returnValue; }

    private:
        std::string _procedure;
        int32_t _returnValue;
    };
}
