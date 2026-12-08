#pragma once

#include "Data/Gen/GameData.h"

// skills.csv 는 서버와 클라이언트·StressBot(SkillTable.cs)이 같은 파일을 읽는다.

// 틀리면 이유(첫 낱말이 열 이름, "range ..."), 맞으면 빈 문자열. 테스트가 직접 부르려고 공개한다.
[[nodiscard]] std::string ValidateSkill(const Common::SkillSpec& spec);
