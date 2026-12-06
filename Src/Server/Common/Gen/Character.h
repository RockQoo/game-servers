// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/character.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
#pragma once

#include <cstdint>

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
    };
}
