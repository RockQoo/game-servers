using GameClient.Net;
using Godot;

namespace GameClient.Game;

/// <summary>
/// 기동 전에 읽는 데이터 테이블(저장소 <c>Data/*.csv</c>) 모음. 서버 <c>GameData::Preload</c>와 같은 모양이다:
/// <b>화면을 띄우기 전에 전부 읽고 서로 맞는지 검사하고</b>, 틀리면 "파일:줄 열" 과 함께 던져 클라이언트가 뜨지 않는다(<c>Main</c>).
/// 표를 늘리면 여기에 읽기 한 줄과 참조 검사를 더한다.
/// </summary>
public sealed class GameData
{
    private GameData(MonsterTable monsters) => Monsters = monsters;

    /// <summary>
    /// 클라이언트 프로젝트(<c>Client/</c>) 옆의 <c>Data/</c>. Godot 의 res:// 밖이라 절대 경로로 연다 -- 저장소에서 바로 띄우는
    /// 확인용 클라이언트라 내보내기(export)는 생각하지 않는다.
    /// </summary>
    public static string DefaultDir =>
        Path.GetFullPath(Path.Combine(ProjectSettings.GlobalizePath("res://"), "..", "Data"));

    /// <summary>몬스터 이름·모델·키.</summary>
    public MonsterTable Monsters { get; }

    /// <summary>zones.csv(→ <see cref="ZoneLayout"/>), monsters.csv. 틀리면 <see cref="InvalidDataException"/>.</summary>
    public static GameData Preload(string dataDir)
    {
        ZoneLayout.Load(Path.Combine(dataDir, "zones.csv"));
        var monsters = MonsterTable.Load(Path.Combine(dataDir, "monsters.csv"),
            model => ResourceLoader.Exists($"res://Assets/Models/{model}.glb"));
        return new GameData(monsters);
    }
}
