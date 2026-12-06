#pragma once

#include <cstdint>
#include <string_view>

#include "Server/Common/Gen/Character.h"   // ECharacterClass(원본 Schema/character.yml)

// 직업 계약. 값은 와이어(C2WLogin·W2CLogin·W2ZEnterZone, 플레이어 출현의 variant)와 DB(players.class_id)에 실린다.
// 수치(HP·이동 속도·기본 공격)는 코드가 아니라 Shared/Data/classes.csv 에 있고, 여기는 "어떤 직업이 있는가"만 정한다 --
// World 는 데이터 표를 읽지 않으므로 새 계정의 직업이 올바른지 이 목록으로 본다(LoginProcessor::HandleLogin).
// 직업을 늘리면 아래를 **전부** 같이 고친다(하나라도 빠지면 증상이 서로 다르게 나온다):
//   0) Shared/Schema/character.yml 의 ECharacterClass 에 값 하나 → Scripts/codegen.ps1 (서버 Gen/Character.h 와 클라이언트 Gen/Character.cs 가 같이 바뀐다)
//   1) 이 파일: kClassKeys 한 줄, IsPlayableClass 의 비교 -- 빠지면 World 는 새 직업을 LoginInvalidInput 으로,
//      Zone 은 classes.csv 의 새 줄을 "코드에 없는 직업 id" 로 거절한다
//   2) Shared/Data/classes.csv 한 줄(서버·클라이언트·봇이 같은 파일을 읽는다. Zone 이 기동 때 빠진 직업을 막는다)
//   3) DB CHECK(Src/Server/Sql/players.sql 의 ck_players_class) -- 열을 더하는 문은 "열이 없으면" 안이라 이미 열이 있는 DB 에서는 다시 돌지
//      않는다. 그래서 그 문을 고치는 것으로는 안 되고, 그 아래에 **정의가 다를 때만** 바꾸는 교체 문을 따로 둔다(sys.check_constraints 의
//      definition 이 새 정의와 다르면 DROP CONSTRAINT → ADD CONSTRAINT ... CHECK (class_id IN (1, 2, 새 id)), 모양은 Src/Server/Sql/players.sql).
//      매번 DROP·ADD 하면 setup 마다 players 전체를 다시 검사하고 그동안 스키마 잠금으로 로그인 생성이 막힌다(리뷰 2차 C1-04).
//      빠지면 새 계정 생성이 DB 오류(LoginDbFailure)다
//   4) 클라이언트 Src/Client/Scripts/Net/ClassTable.cs 의 Keys(StressBot 도 같은 파일을 링크한다) -- 빠지면 클라이언트·봇이 뜨지 않는다
namespace Common
{
    // 기존 계정(열을 더하기 전에 만든 계정)의 직업. Src/Server/Sql/players.sql 의 df_players_class 기본값과 같아야 한다.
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
