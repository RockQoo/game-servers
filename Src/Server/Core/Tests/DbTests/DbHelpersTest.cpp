#include <gtest/gtest.h>

#include "Server/Core/Src/Db/DbCommand.h"
#include "Server/Core/Src/Db/DbException.h"

// DB 없이 도는 부분: 결과 읽기 도우미와 예외 분류.
namespace
{
    using namespace Core;

    TEST(DbHelpersTest, SetAtGivesEmptySetWhenIndexIsOutOfRange)
    {
        const DbResult resultSets{DbResultSet{DbRow{int64_t{1}}}};
        EXPECT_EQ(SetAt(resultSets, 0).size(), 1u);
        EXPECT_TRUE(SetAt(resultSets, 1).empty()) << "SP 가 집합을 덜 내도 크래시하지 않고 빈 결과로 흐른다";
        EXPECT_EQ(FirstRow(resultSets, 1), nullptr);
        EXPECT_EQ(FirstRow(DbResult{DbResultSet{}}), nullptr);
    }

    TEST(DbHelpersTest, GetInt64ReadsBigIntAndTinyIntButNotText)
    {
        const DbRow rowValues{int64_t{-7}, uint8_t{255}, std::string("12")};
        EXPECT_EQ(GetInt64(rowValues, 0), -7);
        EXPECT_EQ(GetInt64(rowValues, 1), 255) << "TINYINT 컬럼도 정수로 읽힌다";
        EXPECT_EQ(GetInt64(rowValues, 2), std::nullopt) << "문자열을 정수로 바꾸지 않는다";
        EXPECT_EQ(GetInt64(rowValues, 3), std::nullopt);
    }

    TEST(DbHelpersTest, GetStringReadsOnlyText)
    {
        const DbRow rowValues{std::string("우편"), int64_t{1}};
        EXPECT_EQ(GetString(rowValues, 0), "우편");
        EXPECT_EQ(GetString(rowValues, 1), std::nullopt);
        EXPECT_EQ(GetString(rowValues, 2), std::nullopt);
    }

    TEST(DbExceptionTest, ClassifiesRetryableSqlStates)
    {
        EXPECT_TRUE(DbException("08S01", "").IsConnectionLost());
        EXPECT_TRUE(DbException("08S01", "").IsTransient());
        EXPECT_TRUE(DbException("40001", "").IsTransient()) << "교착 희생자";
        EXPECT_TRUE(DbException("HYT00", "").IsTransient()) << "타임아웃";
        EXPECT_FALSE(DbException("40001", "").IsConnectionLost());
        EXPECT_FALSE(DbException("42000", "").IsTransient()) << "문법 오류는 다시 해도 같다";
        EXPECT_FALSE(DbException("23000", "").IsTransient()) << "제약 위반도 다시 해도 같다";
    }

    TEST(DbExceptionTest, ProcedureExceptionKeepsNameAndCode)
    {
        const DbProcedureException ex("dbo.usp_x", static_cast<int32_t>(0xA0000001));
        EXPECT_EQ(ex.Procedure(), "dbo.usp_x");
        EXPECT_EQ(static_cast<uint32_t>(ex.ReturnValue()), 0xA0000001u);
        EXPECT_NE(std::string_view(ex.what()).find("0xa0000001"), std::string_view::npos);
    }
}
