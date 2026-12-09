// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/monster.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
#pragma once

#include <cstdint>

namespace Common
{
    // 몬스터 행동 방식. monsters.csv 의 ai 열(소문자 이름: melee·ranged·...)이고, 방식마다 행동 트리가 하나다(MonsterAiComponent::TreeFor).
    // 와이어에는 실리지 않는다.
    enum class EMonsterAi : uint8_t
    {
        // 쫓아가 근접 공격
        Melee = 0,
        // 사거리 끝에서 쏘고, 너무 붙으면 물러난다
        Ranged = 1,
        // HP 가 낮아지면 잠깐 도망쳤다가 돌아와 싸운다
        Coward = 2,
        // 대상을 잡으면 주변 같은 종류를 부른다
        Pack = 3,
        // 집 둘레를 돌다가 발견하면 쫓는다
        Patrol = 4,
        // HP 절반 아래서 광폭화(빠르고 세게) + 주기적인 광역 공격
        Boss = 5,
        // 테스트 몹. 서 있기만 한다(쫓지도 때리지도 않는다). 죽지 않는다 -- HP 가 바닥나면 다시 찬다(Monster 생성자)
        Dummy = 6,
    };

    // 몬스터가 아이템 룻을 고르는 법. monsters.csv 의 drop_pick 열(item·random)이고, 떨어뜨릴지는 drop_chance 가 정한다.
    // 와이어에는 실리지 않는다(룻 출현에는 고른 아이템 종류만 간다).
    enum class EDropPick : uint8_t
    {
        // drop_item 에 적은 아이템 하나(None 이면 아이템 없음)
        Item = 0,
        // 아이템 종류(item.yml EItemType 의 None 밖 전부) 중 하나를 고르게 무작위로. drop_item 은 None 이어야 한다
        Random = 1,
    };
}

// `Common::` 없이 바로 쓰기 위한 전역 노출. enum class 라 열거자는 여전히 타입 이름으로 한정한다.
using Common::EMonsterAi;
using Common::EDropPick;
