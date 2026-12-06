#include "pch.h"
#include "Data/GameData.h"

// 표 사이 검사·2차 가공(사람 코드). 생성된 GameData::Install 이 표마다 Load(+ OnLoaded) → ref 검사 → 이 함수 순서로 부른다.
// 순서: 다른 표가 기대는 것부터 -- 몬스터(보스 광역 기술 = skills 수치), 직업(기술 수치), 스폰(존 좌표·몬스터 행 주소).
// 존·기술·레벨은 OnLoaded 에서 공개 타입을 이미 만들었으므로 PostLoad 가 없다.
void GameData::PostLoad()
{
    _monsters.PostLoad(*this);
    _classes.PostLoad(*this);
    _spawns.PostLoad(*this);
}
