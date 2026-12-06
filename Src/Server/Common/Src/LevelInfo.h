#pragma once

// Common::LevelInfo 은 Shared/Schema/info.yml 이 원본이고 Gen/Info.h 로 생성된다(우편·재화·아이템·레벨·태스크 데이터가 한 파일, 클라이언트 C# 도 같은 원본).
// 필드를 고칠 때는 yml 을 고치고 Scripts/codegen.ps1 을 돌린 뒤 구현한다. include 자리를 그대로 두려고 이 파일을 남긴다.
#include "Server/Common/Gen/Info.h"

namespace Common
{
    // 새 계정·열을 더하기 전 계정의 시작 값. Src/Server/Sql/players.sql 의 df_players_level·df_players_exp 기본값과 같아야 한다.
    inline constexpr LevelInfo kStartLevel{.level = 1, .exp = 0};
}
