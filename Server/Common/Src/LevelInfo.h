#pragma once

#include <cstdint>

#include "Server/Core/Src/Packet/ByteReader.h"
#include "Server/Core/Src/Packet/ByteWriter.h"

namespace Common
{
    // 플레이어 한 명의 레벨과 경험치(Docs/levels.html). **World 와 Zone 이 같은 타입을 쓴다**(CurrencyInfo 와 같은 근거) --
    // DB(players.level·exp) → World LevelCache → W2ZEnterZone → Zone LevelModel → 태스크(LevelUpdate) → World·클라이언트.
    //
    //   level  1 부터. 상한은 Data/levels.csv 의 마지막 줄(exp_to_next 0)이 정하고 코드 상한은 uint8_t(255)다
    //   exp    **이 레벨 안에서** 모은 양(레벨이 오르면 넘친 만큼만 남는다). 최대 레벨이면 0 에 멈춘다
    //
    // 수치(다음 레벨까지 필요한 양, HP·피해 백분율)는 코드가 아니라 levels.csv 에 있다. World 는 표를 읽지 않으므로 값을 판정하지 않고
    // 존이 정한 결과를 거울처럼 들고 있는다(이전 값이 캐시와 같은지만 본다, LevelCache::Verify).
    struct LevelInfo
    {
        uint8_t level{1};
        int32_t exp{};

        [[nodiscard]] constexpr bool operator==(const LevelInfo&) const noexcept = default;

        // 레벨(1바이트) + 경험치(4바이트) = 5바이트.
        SERIALIZE_FIELDS(level, exp)
    };

    // 새 계정·열을 더하기 전 계정의 시작 값. Sql/players.sql 의 df_players_level·df_players_exp 기본값과 같아야 한다.
    inline constexpr LevelInfo kStartLevel{.level = 1, .exp = 0};
}
