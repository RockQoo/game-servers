#pragma once

#include "Data/Gen/GameData.h"

// 데이터 테이블(Shared/Data/*.csv) 모음. **전역 하나**라 어디서든 꺼내 쓰고, 꺼낸 행은 **읽기 전용(const)** 이다:
//
//   GetGameData().Get<MonsterSpec>(id)          monsters.csv 한 줄. 없으면 nullptr
//   GetGameData().Get<ZoneDef>(zoneId)          zones.csv 한 줄(좌표 범위까지 계산된 것)
//   GetGameData().Get<ZoneSpawnList>(zoneId)    spawns.csv 를 존마다 모은 것
//   GetGameData().Get<ClassSpec>(class)         classes.csv 한 줄(직업 수치, 기술은 skills.csv 수치로 채워진 것)
//   GetGameData().Get<Common::SkillSpec>(id)    skills.csv 한 줄(기술)
//   GetGameData().Get<LevelSpec>(level)         levels.csv 한 줄(레벨, GetAll 은 1 부터 빈 칸 없이)
//   GetGameData().GetAll<ZoneDef>()             표 전체(span)
//   GetGameData().Get<MonsterRow>(id)           csv 행 그대로(생성된 행 구조체, 표마다 <이름>Row)
//
// 행 타입 하나 = 표 하나다. 행 타입은 `using Key = ...;` 로 찾는 열의 타입을 밝힌다. 없는 표를 Get 하면 컴파일 오류다.
//
// 표 클래스·행 구조체·GameData(멤버·Load·LoadFromText·Get 분기·ref 검사)는 Shared/Schema/game-data.yml 에서 생성된다(Data/Gen/GameData.h·.cpp).
// 사람 코드는 표마다 Data/<표 클래스>.cpp 의 훅 두 개다:
//
//   OnLoaded : 그 표 Load 끝 -- 생성된 형식·범위·열거형·목록·키 겹침 검사 뒤 표 안 특수 검사(같은 칸에 두 존, 직업 key 와 코드 이름,
//              레벨 순서 등)와 공개 타입(ZoneDef·MonsterSpec·ClassSpec·SkillSpec·LevelSpec) 만들기
//   PostLoad : 다 읽고 ref 검사(spawns 의 존·몬스터, classes 의 기술)가 끝난 뒤 -- 표 사이 특수 검사·2차 가공(보스 광역 기술,
//              직업 기술 수치, 존별 스폰 순서). 부르는 순서는 Data/PostLoad.cpp 의 GameData::PostLoad
//
// 틀리면 파일:줄과 함께 던지고 전역은 바꾸지 않는다 -- 기동 때는 비어 있는 채로, 이미 읽은 표가 있으면 그대로다
// (다 만든 뒤에만 바꾼다, GameDataTest.AFailedLoadKeepsThePreviousData). main 은 로그를 남기고 끝낸다. 조용히 기본값이나 빈 존으로 뜨는 것보다 낫다.
// 표를 늘리면: Shared/Schema/game-data.yml 에 표 하나 → Scripts/codegen.ps1 → 훅이 있으면 Data/<표 클래스>.cpp(+ PostLoad.cpp 한 줄),
// ZoneServer.vcxproj 에 그 .cpp 한 줄. CSV 를 읽는 서버는 모두 이 모양을 따른다.
//
// 읽고 나면 바뀌지 않는다. 서버 스레드가 뜨기 전에 다 읽으므로 잠금 없이 여러 스레드가 읽는다.
// MonsterSpawner 가 몬스터 행의 주소를 들고 있으므로 존보다 오래 산다(프로세스가 끝날 때까지, 테스트만 Unload).
