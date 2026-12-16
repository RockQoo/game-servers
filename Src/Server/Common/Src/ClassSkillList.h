#pragma once

#include <charconv>
#include <optional>
#include <ranges>
#include <string_view>
#include <vector>

#include "Server/Common/Gen/Ids.h"

// classes.csv 의 basic_skills·skills 열("1|8|9", 기본 공격 연타 단계와 퀵슬롯 기술). World(오프라인 시작 검사)와 BotServer(봇 기술)가 같은 규칙으로 읽는다:
// 따로 읽으면 열 형식이 바뀔 때 한쪽만 고쳐져 World 는 받고 봇은 바꾸는 식으로 갈린다. ZoneServer 는 생성 코드(game-data.yml)로 읽는다.
namespace Common
{
    // 숫자가 아니거나 0 이거나 "1||2" 처럼 빈 조각이 있으면 nullopt. 빈 문자열은 빈 목록이다(기술 없는 직업의 skills) --
    // 비면 안 되는 열(basic_skills)은 부르는 쪽이 본다. 오류 위치(파일:줄)는 부르는 쪽이 붙인다.
    [[nodiscard]] inline std::optional<std::vector<SkillId>> ParseClassSkillList(const std::string_view text)
    {
        std::vector<SkillId> skills;
        if (text.empty())
        {
            return skills;
        }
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
        return skills;
    }
}
