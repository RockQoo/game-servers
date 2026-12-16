// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/character.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
#pragma once

#include <array>
#include <cstdint>

#include "Server/Core/Src/Base/EnumNames.h"

namespace Common
{
    // 직업. 값은 와이어(C2WLogin·W2CLogin·W2ZEnterZone, 플레이어 출현의 variant)와 DB(players.class_id)에 실린다.
    // 수치는 Shared/Data/classes.csv 에 있다. 직업을 늘릴 때 같이 고칠 곳은 Src/Server/Common/Src/CharacterClass.h 맨 위.
    enum class ECharacterClass : uint8_t
    {
        // 와이어에서 "고르지 않았다"(로그인 요청) / 예약값. DB 에는 들어가지 않는다
        None = 0,
        // 기사: HP 높고 근접
        Knight = 1,
        // 마법사: HP 낮고 사거리 김
        Mage = 2,
        // 궁수: 기술 없이 기본 공격(즉시 맞는 직선 화살) 하나
        Archer = 3,
    };

    // ECharacterClass 의 값 전부(선언 순서). yml 에 값을 더하면 이 목록도 같이 늘어난다.
    inline constexpr std::array kECharacterClassValues{ECharacterClass::None, ECharacterClass::Knight, ECharacterClass::Mage, ECharacterClass::Archer};

    // 받은 값(와이어·DB·csv)이 정의 안인지. 값을 더하면 같이 늘어나 손으로 따라 고칠 곳이 없다.
    [[nodiscard]] constexpr bool IsKnown(const ECharacterClass value) noexcept
    {
        switch (value)
        {
        case ECharacterClass::None:
        case ECharacterClass::Knight:
        case ECharacterClass::Mage:
        case ECharacterClass::Archer:
            return true;
        }
        return false;
    }

    // ECharacterClass 의 이름 표(csv·로그 글자 = 값 이름의 snake_case, 선언 순서). Core::FindEnum·NameOf 로 찾는다.
    inline constexpr std::array kECharacterClassNames{
        Core::EnumName{"none", ECharacterClass::None},
        Core::EnumName{"knight", ECharacterClass::Knight},
        Core::EnumName{"mage", ECharacterClass::Mage},
        Core::EnumName{"archer", ECharacterClass::Archer},
    };
}
