#pragma once

#include <charconv>
#include <optional>
#include <ranges>
#include <string_view>
#include <vector>

#include "Server/Common/Gen/Ids.h"

// classes.csv 의 skills 열("1|2|3|7", 첫 칸이 기본 공격). World(오프라인 시작 검사)와 BotServer(봇 기술)가 같은 규칙으로 읽는다:
// 따로 읽으면 열 형식이 바뀔 때 한쪽만 고쳐져 World 는 받고 봇은 바꾸는 식으로 갈린다. ZoneServer 는 생성 코드(game-data.yml)로 읽는다.
namespace Common
{
    // 칸이 비었거나 숫자가 아니거나 0 이면 nullopt. 오류 위치(파일:줄)는 부르는 쪽이 붙인다.
    [[nodiscard]] inline std::optional<std::vector<SkillId>> ParseClassSkillList(const std::string_view text)
    {
        std::vector<SkillId> skills;
        for (const auto part : std::views::split(text, '|'))
        {
            const std::string_view cell(part.begin(), part.end());
            uint8_t value{};
            const auto [ptr, error] = std::from_chars(cell.data(), cell.data() + cell.size(), value);
            if (error != std::errc{} || ptr != cell.data() + cell.size() || value == 0)
            {
                return std::nullopt;
            }
            skills.push_back(SkillId{value});
        }
        // 빈 문자열은 split 이 조각을 내지 않아 위 검사를 지나 빈 목록이 된다(받는 쪽은 첫 칸을 기본 공격으로 꺼낸다).
        if (skills.empty())
        {
            return std::nullopt;
        }
        return skills;
    }
}
