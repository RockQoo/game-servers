#pragma once

// LevelInfo 원본은 Shared/Schema/info.yml(Gen/Info.h). 이 파일은 값만 둔다.
#include "Server/Common/Gen/Info.h"

namespace Common
{
    // Src/Server/Sql/players.sql 의 df_players_level·df_players_exp 기본값과 같아야 한다.
    inline constexpr LevelInfo kStartLevel{.level = 1, .exp = 0};
}
