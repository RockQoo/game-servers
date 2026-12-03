#pragma once

namespace Core
{
    // ODBC 수준의 실패를 알리는 예외(연결 끊김, 문법 오류, 제약 위반 등).
    //
    // SP 자신이 코드로 알리는 실패는 아래 DbProcedureException 쪽이다. 둘을 나눈 이유는
    // **복구 방법이 다르기 때문**이다 -- ODBC 실패는 재연결로 살아날 수 있지만, SP가
    // 돌려준 에러 코드는 다시 시도해도 같은 결과다.
    //
    // 에러 종류는 문자열이 아니라 **SQLSTATE**(ODBC 표준 5자 코드)로 식별한다 -- 메시지 문자열은
    // 드라이버/로캘에 따라 달라져서 파싱 대상이 못 된다.
    class DbException : public std::runtime_error
    {
    public:
        DbException(std::string sqlState, const std::string& message)
            : std::runtime_error(message)
            , _sqlState(std::move(sqlState))
        {
        }

        [[nodiscard]] const std::string& SqlState() const noexcept { return _sqlState; }

        // 08xxx: 연결 자체가 죽었다. 핸들이 살아 있는 것처럼 남아 있으므로 받은 쪽이
        // DbConnection::Disconnect로 버려야 다음 작업이 새로 연결한다.
        [[nodiscard]] bool IsConnectionLost() const noexcept { return _sqlState.starts_with("08"); }

        // 다시 시도하면 될 수 있는 실패: 연결 끊김, 교착 희생자(40001), 타임아웃(HYT00).
        // 트랜잭션은 통째로 롤백된 뒤라 다시 해도 반쯤 적용된 채 두 번 쓰이지 않는다.
        [[nodiscard]] bool IsTransient() const noexcept
        {
            return IsConnectionLost() || _sqlState == "40001" || _sqlState == "HYT00";
        }

    private:
        std::string _sqlState;
    };

    // SP가 RETURN으로 돌려준 0이 아닌 코드.
    //
    // 코드 대역은 SP 골격이 정한다 -- 상위 바이트가 분류(진입 가드 / 예외 / 콘텐츠별 업무 거절)를
    // 가른다. 여기서 코드 의미를 해석하지 않는 이유는 Core가 콘텐츠를 모르는 것과 같다: 해석은
    // 그 코드를 정한 콘텐츠 쪽 일이다.
    //
    // **예외로 만든 이유**: 던져야 Execute의 트랜잭션 경로가 롤백을 태운다. 반환값으로
    // 돌려주면 호출부가 검사를 빠뜨렸을 때 실패한 작업이 그대로 커밋된다.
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
