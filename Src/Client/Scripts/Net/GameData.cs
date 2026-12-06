namespace GameClient.Net;

/// <summary>
/// 데이터 테이블 모음의 사람 코드. 표 클래스·행·읽기(형식·범위·키 겹침·ref)·<c>Get&lt;T&gt;</c>은 <c>Shared/Schema/game-data.yml</c>에서 생성된다(Gen/GameData.cs).
/// 쓰는 곳:
/// <code>
///   GameData.Instance.Get&lt;MonsterLook&gt;(id)        monsters.csv 한 줄. 없으면 null
///   GameData.Instance.Get&lt;ZoneLayout.Zone&gt;(id)    zones.csv 한 줄(좌표 셈은 ZoneLayout)
///   GameData.Instance.Get&lt;ClassSpec&gt;(id)          classes.csv 한 줄(직업, 기술 수치까지)
///   GameData.Instance.Get&lt;SkillSpec&gt;(id)          skills.csv 한 줄(기술)
///   GameData.Instance.Get&lt;LevelSpec&gt;(level)       levels.csv 한 줄(레벨, 경험치 막대는 GameData.Levels)
///   GameData.Instance.GetAll&lt;MonsterLook&gt;()
/// </code>
/// 클라이언트는 화면을 띄우기 전(<c>Main</c>), 봇은 시작할 때 <see cref="Load"/>를 한 번 부른다. 표를 늘리면 yml 에 표를 더하고,
/// 표 사이 검사·파생 값이 있으면 그 표의 PostLoad 를 아래 <see cref="PostLoad"/>에 한 줄 더한다.
/// </summary>
public sealed partial class GameData
{
    /// <summary>levels.csv 전체(경험치 막대·"Lv 3  50 / 350" 글자). Load 전에 부르면 던진다.</summary>
    public static LevelTable Levels => Instance.LevelTable;

    // 표 사이(ref 검사 뒤). 직업은 기술 수치를 채운다.
    private partial void PostLoad()
    {
        ClassTable.PostLoad(SkillTable);
    }
}
