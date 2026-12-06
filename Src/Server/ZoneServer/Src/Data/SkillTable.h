#pragma once

#include "Data/Gen/GameData.h"

// 기술 테이블 Shared/Data/skills.csv. 서버와 클라이언트·StressBot(SkillTable.cs)이 **같은 파일**을 읽는다.
//
//   기술마다 한 줄: id(1~254, 와이어의 기술 번호), shape·origin(모양), range·size·angle·width(크기), cast_ms(시전),
//   cooldown_ms·damage, projectile_speed(투사체), max_targets, effect·duration_ms(자기 효과 기술 self 만, 열이 없으면 none·0)
//
// 표 클래스 SkillTable(행 SkillRow, Load·Find·All)은 Shared/Schema/game-data.yml 에서 생성된다(Data/Gen/GameData.h). 표 하나만 읽는 테스트는
// GameData 없이 `SkillTable table; table.Load(file);` 로 쓴다. 모양마다 맞는 열 조합은 아래 ValidateSkill 을 OnLoaded(Data/SkillTable.cpp)가 본다.

// 모양마다 맞는 열 조합인가. 틀리면 이유(첫 낱말이 열 이름, "range ..."), 맞으면 빈 문자열. 테스트가 직접 본다.
[[nodiscard]] std::string ValidateSkill(const Common::SkillSpec& spec);
