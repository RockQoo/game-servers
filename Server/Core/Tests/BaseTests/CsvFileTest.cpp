#include <gtest/gtest.h>

#include "Server/Core/Src/Base/CoreException.h"
#include "Server/Core/Src/Base/CsvFile.h"

namespace
{
    using Core::CoreException;
    using Core::CsvFile;

    TEST(CsvFileTest, ReadsColumnsByNameAndSkipsCommentsAndBlankLines)
    {
        const auto csv = CsvFile::Parse("\xEF\xBB\xBF" "id, name ,hp\n"
                                        "# 주석\n"
                                        "\n"
                                        "1, goblin, 40\r\n"
                                        "2,\"orc, brute\",120\n",
                                        "t.csv");

        ASSERT_EQ(csv.Rows().size(), 2u);
        EXPECT_TRUE(csv.HasColumn("name")) << "BOM 과 앞뒤 공백을 지운다";
        EXPECT_EQ(csv.Rows()[0].Text("name"), "goblin");
        EXPECT_EQ(csv.Rows()[0].Int("hp", 1, 1000), 40);
        EXPECT_EQ(csv.Rows()[1].Text("name"), "orc, brute") << "따옴표 안의 쉼표는 칸을 나누지 않는다";
        EXPECT_EQ(csv.Rows()[1].Line(), 5u) << "주석·빈 줄도 줄 번호에 센다";
    }

    TEST(CsvFileTest, DoubledQuoteInsideQuotesIsOneQuote)
    {
        const auto csv = CsvFile::Parse("a,b\n\"say \"\"hi\"\"\",x\n", "t.csv");
        EXPECT_EQ(csv.Rows()[0].Text("a"), "say \"hi\"");
    }

    TEST(CsvFileTest, RowsStillPointAtTheTableAfterMove)
    {
        auto first = CsvFile::Parse("a\n1\n", "first.csv");
        const CsvFile moved = std::move(first);
        EXPECT_EQ(moved.Rows()[0].Where("a"), "first.csv:2 a");
    }

    TEST(CsvFileTest, ParsesFloats)
    {
        const auto csv = CsvFile::Parse("speed\n12.5\n", "t.csv");
        EXPECT_FLOAT_EQ(csv.Rows()[0].Float("speed", 0.0f, 100.0f), 12.5f);
    }

    TEST(CsvFileTest, BadDataThrowsWithFileAndLine)
    {
        const auto expectThrow = [](const std::string_view text, const std::string_view expected)
        {
            try
            {
                const auto csv = CsvFile::Parse(text, "bad.csv");
                (void)csv.Rows()[0].Int("hp", 1, 100);
                ADD_FAILURE() << "던지지 않았다: " << text;
            }
            catch (const CoreException& ex)
            {
                EXPECT_NE(std::string_view(ex.what()).find(expected), std::string_view::npos) << ex.what();
            }
        };

        expectThrow("hp,name\n1\n", "bad.csv:2 칸이 1개다");
        expectThrow("hp\nabc\n", "bad.csv:2 hp 정수가 아니다");
        expectThrow("hp\n12x\n", "정수가 아니다");
        expectThrow("hp\n500\n", "1~100 밖이다");
        expectThrow("name\nx\n", "'hp' 열이 없다");
        expectThrow("hp,hp\n1,2\n", "겹친다");
        expectThrow("hp\n\"1\n", "따옴표가 닫히지 않았다");
        expectThrow("# 비어 있음\n", "열 이름 줄이 없다");
    }

    TEST(CsvFileTest, MissingFileThrows)
    {
        EXPECT_THROW((void)CsvFile::Load("no-such-dir/no-such.csv"), CoreException);
    }
}
