#include "pch.h"
#include "Data/GameData.h"

// 생성된 GameData::Install 이 ref 검사 뒤에 부른다. 순서는 다른 표가 기대는 것부터(몬스터·직업 → 스폰).
// 존·기술·레벨은 OnLoaded 에서 공개 타입을 다 만들어 PostLoad 가 없다.
void GameData::PostLoad()
{
    _monsters.PostLoad(*this);
    _classes.PostLoad(*this);
    _spawns.PostLoad(*this);
    _npcShopItems.PostLoad(*this);
}
