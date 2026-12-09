namespace GameClient.Net;

/// <summary>
/// 표 클래스·행·읽기·<c>Get&lt;T&gt;</c>은 <c>Shared/Schema/game-data.yml</c>에서 생성된다(Gen/GameData.cs). 여기는 표 사이 훅만.
/// 클라이언트는 화면을 띄우기 전(<c>Main</c>), 봇은 시작할 때 <see cref="Load"/>를 한 번 부른다.
/// 표 사이 검사·파생 값이 있는 표를 늘리면 그 표의 PostLoad 를 <see cref="PostLoad"/>에 한 줄 더한다.
/// </summary>
public sealed partial class GameData
{
    /// <summary>Load 전에 부르면 던진다.</summary>
    public static LevelTable Levels => Instance.LevelTable;

    // ref 검사 뒤에 불린다.
    private partial void PostLoad()
    {
        ClassTable.PostLoad(SkillTable);
        PropTable.PostLoad(ZoneTable);
    }
}
