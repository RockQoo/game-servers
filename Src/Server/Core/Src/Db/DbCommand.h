#pragma once

namespace Core
{
    // 문자열은 UTF-8 로 들고 UTF-16(NVARCHAR) 변환은 바인딩 직전 DbConnection 한 곳에서만 한다.
    // uint8_t 는 TINYINT 컬럼과 바인딩 타입을 맞추려고 따로 둔다.
    using DbValue = std::variant<int64_t, uint8_t, std::string>;

    // procedure 는 `dbo.usp_mails_upsert` 처럼 스키마까지 적는다. 서버는 전부 SP 를 거치므로
    // 임의 SQL 을 넣는 통로를 두지 않는다.
    struct DbCommand
    {
        std::string procedure;
        std::vector<DbValue> params;
    };

    // 컬럼 순서는 SP 의 SELECT 절 순서 그대로다.
    using DbRow = std::vector<DbValue>;

    using DbResultSet = std::vector<DbRow>;

    // SELECT 한 번 = 집합 하나. 커맨드가 여러 개면 집합이 실행 순서대로 이어 붙는다.
    using DbResult = std::vector<DbResultSet>;

    // 없으면 빈 집합: SP 를 고쳐 집합이 줄어도 크래시가 아니라 "빈 결과"로 흐른다.
    [[nodiscard]] inline const DbResultSet& SetAt(const DbResult& resultSets, const size_t index)
    {
        static const DbResultSet s_emptyRows;
        return index < resultSets.size() ? resultSets[index] : s_emptyRows;
    }

    [[nodiscard]] inline const DbRow* FirstRow(const DbResult& resultSets, const size_t index = 0)
    {
        const auto& rows = SetAt(resultSets, index);
        return rows.empty() ? nullptr : &rows.front();
    }

    // 개수·타입이 어긋나면 nullopt: 인덱스로 직접 꺼내면 SP 를 고쳤을 때 조용히 깨진다.
    [[nodiscard]] inline std::optional<int64_t> GetInt64(const DbRow& rowValues, const size_t index)
    {
        if (index >= rowValues.size())
        {
            return std::nullopt;
        }

        return std::visit(
            []<typename T>(const T& value) -> std::optional<int64_t>
            {
                if constexpr (std::is_integral_v<T>)
                {
                    return static_cast<int64_t>(value);
                }
                else
                {
                    return std::nullopt;
                }
            },
            rowValues[index]);
    }

    [[nodiscard]] inline std::optional<std::string> GetString(const DbRow& rowValues, const size_t index)
    {
        if (index >= rowValues.size())
        {
            return std::nullopt;
        }

        if (const auto* value = std::get_if<std::string>(&rowValues[index]))
        {
            return *value;
        }

        return std::nullopt;
    }

    // DB 레인 스레드에서 불린다 -- 서버 상태를 만지려면 그 상태의 레인으로 다시 던진다.
    // isSuccess 가 false 면 resultSets 는 비어 있다.
    using DbCallback = std::function<void(const uint64_t ownerId, const bool isSuccess, const DbResult& resultSets)>;
}
