// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/monster.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
namespace GameClient.Net;

/// <summary>
/// 몬스터 행동 방식. monsters.csv 의 ai 열(소문자 이름: melee·ranged·...)이고, 방식마다 행동 트리가 하나다(MonsterAiComponent::TreeFor).
/// 와이어에는 실리지 않는다.
/// </summary>
public enum MonsterAi : byte
{
    /// <summary>쫓아가 근접 공격</summary>
    Melee = 0,
    /// <summary>사거리 끝에서 쏘고, 너무 붙으면 물러난다</summary>
    Ranged = 1,
    /// <summary>HP 가 낮아지면 잠깐 도망쳤다가 돌아와 싸운다</summary>
    Coward = 2,
    /// <summary>대상을 잡으면 주변 같은 종류를 부른다</summary>
    Pack = 3,
    /// <summary>집 둘레를 돌다가 발견하면 쫓는다</summary>
    Patrol = 4,
    /// <summary>HP 절반 아래서 광폭화(빠르고 세게) + 주기적인 광역 공격</summary>
    Boss = 5,
    /// <summary>테스트 몹. 서 있기만 한다(쫓지도 때리지도 않는다). 죽지 않는다 -- HP 가 바닥나면 다시 찬다(Monster 생성자)</summary>
    Dummy = 6,
}
