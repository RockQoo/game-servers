#pragma once

// 원본은 Shared/Schema/info.yml(Gen/Info.h). include 자리를 지키려고 남긴 파일이다.
#include "Server/Common/Gen/Info.h"

namespace Common
{
    // Src/Server/Sql/players.sql 의 df_players_level·df_players_exp 기본값과 같아야 한다.
    inline constexpr LevelInfo kStartLevel{.level = 1, .exp = 0};
}
