#pragma once

#include <cstdint>
#include <string_view>

// 직업 계약. 값은 와이어(C2WLogin·W2CLogin·W2ZEnterZone, 플레이어 출현의 variant)와 DB(players.class_id)에 실린다.
// 수치(HP·이동 속도·기본 공격)는 코드가 아니라 Data/classes.csv 에 있고, 여기는 "어떤 직업이 있는가"만 정한다 --
// World 는 데이터 표를 읽지 않으므로 새 계정의 직업이 올바른지 이 목록으로 본다(LoginProcessor::HandleLogin).
// 직업을 늘리면: 열거자 하나, kClassKeys 한 줄, classes.csv 한 줄(Zone 이 기동 때 빠진 직업을 막는다), 클라이언트 csv 그대로.
namespace Common
{
    enum class ECharacterClass : uint8_t
    {
        None = 0,     // 와이어에서 "고르지 않았다"(로그인 요청) / 예약값. DB 에는 들어가지 않는다
        Knight = 1,   // 기사: HP 높고 근접
        Mage = 2,     // 마법사: HP 낮고 사거리 김
    };

    // 기존 계정(열을 더하기 전에 만든 계정)의 직업. Sql/players.sql 의 df_players_class 기본값과 같아야 한다.
    inline constexpr ECharacterClass kDefaultClass = ECharacterClass::Knight;

    // classes.csv 의 key 열과 맞춰 보는 이름(id 와 key 가 어긋난 줄을 기동 때 막는다). 순서 = 열거자 값.
    inline constexpr std::string_view kClassKeys[] = {"", "knight", "mage"};

    // 새 계정이 고를 수 있는 직업인가. None 과 모르는 값은 아니다.
    [[nodiscard]] constexpr bool IsPlayableClass(const ECharacterClass value) noexcept
    {
        return value == ECharacterClass::Knight || value == ECharacterClass::Mage;
    }

    [[nodiscard]] constexpr std::string_view ClassKeyOf(const ECharacterClass value) noexcept
    {
        return IsPlayableClass(value) ? kClassKeys[static_cast<uint8_t>(value)] : std::string_view{};
    }

    static_assert(IsPlayableClass(kDefaultClass));
    static_assert(ClassKeyOf(ECharacterClass::Mage) == "mage");
}
