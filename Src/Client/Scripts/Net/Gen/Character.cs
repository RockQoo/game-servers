// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/character.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
namespace GameClient.Net;

/// <summary>
/// 직업. 값은 와이어(C2WLogin·W2CLogin·W2ZEnterZone, 플레이어 출현의 variant)와 DB(players.class_id)에 실린다.
/// 수치는 Shared/Data/classes.csv 에 있다. 직업을 늘릴 때 같이 고칠 곳은 Src/Server/Common/Src/CharacterClass.h 맨 위.
/// </summary>
public enum CharacterClass : byte
{
    /// <summary>와이어에서 "고르지 않았다"(로그인 요청) / 예약값. DB 에는 들어가지 않는다</summary>
    None = 0,
    /// <summary>기사: HP 높고 근접</summary>
    Knight = 1,
    /// <summary>마법사: HP 낮고 사거리 김</summary>
    Mage = 2,
    /// <summary>궁수: 기술 없이 기본 공격(즉시 맞는 직선 화살) 하나</summary>
    Archer = 3,
}
