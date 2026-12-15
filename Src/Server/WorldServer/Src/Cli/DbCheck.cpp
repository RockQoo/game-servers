#include "pch.h"
#include "Cli/DbCheck.h"

#include "Server/Core/Src/Db/DbConnection.h"
#include "Db/PasswordHash.h"

namespace
{
    // 터미널 기록·수집 로그에 자격 증명이 남지 않게.
    [[nodiscard]] std::string MaskPassword(const std::string& connectionString)
    {
        std::string upper = connectionString;
        std::transform(upper.begin(), upper.end(), upper.begin(),
                       [](const char ch) { return static_cast<char>(std::toupper(static_cast<uint8_t>(ch))); });

        std::string masked = connectionString;
        for (const std::string_view key : {std::string_view{"PWD="}, std::string_view{"PASSWORD="}})
        {
            for (size_t pos = upper.find(key); pos != std::string::npos; pos = upper.find(key, pos + 1))
            {
                const size_t valueBegin = pos + key.size();
                const size_t valueEnd = std::min(upper.find(';', valueBegin), upper.size());
                std::fill(masked.begin() + static_cast<std::ptrdiff_t>(valueBegin),
                          masked.begin() + static_cast<std::ptrdiff_t>(valueEnd), '*');
            }
        }
        return masked;
    }
}

int32_t RunDbCheck(const std::string& connectionString)
{
    std::cout << "[dbcheck] 연결 문자열: " << MaskPassword(connectionString) << "\n";

    try
    {
        Core::DbConnection dbConnection(connectionString);

        Core::DbResult resultSets;
        dbConnection.Execute({Core::DbCommand{"dbo.usp_players_select", {std::string("tester1")}}},
                           false, &resultSets);

        const auto* const rowValues = Core::FirstRow(resultSets);
        if (rowValues == nullptr)
        {
            std::cout << "[dbcheck] FAIL: tester1 계정이 없습니다. Src/Server/Sql/README.md 순서대로 스키마와 시드를 먼저 적용하세요.\n";
            return EXIT_FAILURE;
        }

        const auto playerId = Core::GetInt64(*rowValues, 0);
        const auto storedHash = Core::GetString(*rowValues, 2);
        if (!playerId || !storedHash)
        {
            std::cout << "[dbcheck] FAIL: usp_players_select의 결과 컬럼 형태가 예상과 다릅니다.\n";
            return EXIT_FAILURE;
        }

        std::cout << "[dbcheck] 조회 OK  playerId=" << *playerId << "\n";

        // 시드 해시는 .NET Rfc2898DeriveBytes 로 만들었다: 통과하면 CNG 구현과 .NET 이 같은 값을 낸다는 교차 검증이다.
        const bool isCorrectAccepted = IsPasswordCorrect("0000", *storedHash);
        const bool isWrongAccepted = IsPasswordCorrect("wrong-password", *storedHash);

        std::cout << "[dbcheck] 비밀번호 정답 검증: " << (isCorrectAccepted ? "PASS" : "FAIL") << "\n";
        std::cout << "[dbcheck] 오답 거부 검증:   " << (!isWrongAccepted ? "PASS" : "FAIL") << "\n";

        return (isCorrectAccepted && !isWrongAccepted) ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    catch (const Core::DbException& ex)
    {
        std::cout << "[dbcheck] FAIL: " << ex.what() << " (SQLSTATE=" << ex.SqlState() << ")\n";
        return EXIT_FAILURE;
    }
}
