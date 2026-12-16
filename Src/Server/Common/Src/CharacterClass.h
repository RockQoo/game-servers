#pragma once

#include <cstdint>
#include <string_view>

// ECharacterClass·kECharacterClassValues·kECharacterClassNames(원본 Schema/character.yml)
#include "Server/Common/Gen/Character.h"
#include "Server/Core/Src/Base/EnumNames.h"

// 수치는 Shared/Data/classes.csv 에 있고 여기는 "어떤 직업이 있는가"만 정한다. World 는 classes.csv 의 기술 열만 읽어 직업은 이 목록으로 검사한다.
// 직업을 늘리면 아래를 전부 같이 고친다(빠진 곳마다 증상이 다르다). 직업 목록·csv key(값 이름의 snake_case)는 생성물이라 C++ 쪽 손 목록은 없다:
//   0) Shared/Schema/character.yml → Scripts/codegen.ps1
//   1) Shared/Data/classes.csv 한 줄 -- 빠지면 Zone 이 기동을 멈춘다
//   2) Src/Server/Sql/players.sql 의 ck_players_class -- 열 추가 문은 이미 열이 있는 DB 에서는 다시 안 돈다. 그 파일 설명대로 교체 배치를 따로 둔다.
//      빠지면 새 계정 생성이 LoginDbFailure
//   3) Src/Client/Scripts/Net/ClassTable.cs 의 Keys -- 빠지면 클라이언트·봇이 뜨지 않는다
namespace Common
{
    // 열을 더하기 전에 만든 계정의 직업(새 계정 기본값 아님, 새 계정은 직업이 없으면 307). players.sql 의 df_players_class 와 같아야 한다.
    inline constexpr ECharacterClass kDefaultClass = ECharacterClass::Knight;

    // None 은 "고르지 않았다"라 직업이 아니다.
    [[nodiscard]] constexpr bool IsPlayableClass(const ECharacterClass value) noexcept
    {
        return value != ECharacterClass::None && IsKnown(value);
    }

    // classes.csv 의 key 열과 맞춰 본다. 직업이 아니면 빈 문자열.
    [[nodiscard]] constexpr std::string_view ClassKeyOf(const ECharacterClass value) noexcept
    {
        return IsPlayableClass(value) ? Core::NameOf(kECharacterClassNames, value) : std::string_view{};
    }

    static_assert(IsPlayableClass(kDefaultClass));
    static_assert(!IsPlayableClass(ECharacterClass::None));
    static_assert(ClassKeyOf(ECharacterClass::Knight) == "knight");
    static_assert(ClassKeyOf(ECharacterClass::Mage) == "mage");
    static_assert(ClassKeyOf(ECharacterClass::Archer) == "archer");
    static_assert(ClassKeyOf(ECharacterClass::None).empty());
}
