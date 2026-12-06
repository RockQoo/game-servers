using GameClient.Net;
using Godot;

namespace GameClient.Game;

/// <summary>
/// 데이터 테이블(저장소 <c>Data/*.csv</c>) 모음. 서버 <c>GameData</c>와 같은 모양이다 -- <b>전역 하나</b>라 어디서든 꺼내 쓰고,
/// 꺼낸 행은 읽기 전용(record struct 값)이다:
/// <code>
///   GameData.Instance.Get&lt;MonsterLook&gt;(id)        monsters.csv 한 줄. 없으면 null
///   GameData.Instance.Get&lt;ZoneLayout.Zone&gt;(id)    zones.csv 한 줄
///   GameData.Instance.Get&lt;ClassSpec&gt;(id)          classes.csv 한 줄(직업, 기술 수치까지)
///   GameData.Instance.Get&lt;SkillSpec&gt;(id)          skills.csv 한 줄(기술)
///   GameData.Instance.Get&lt;LevelSpec&gt;(level)       levels.csv 한 줄(레벨, 경험치 막대는 GameData.Levels)
///   GameData.Instance.GetAll&lt;MonsterLook&gt;()
/// </code>
/// 행 타입 하나 = 표 하나다(<see cref="IDataRow"/>). 없는 표를 Get 하면 던진다.
/// <para>
/// 화면을 띄우기 전에 <see cref="Load"/>를 한 번 부른다(<c>Main</c>). 두 단계다: <b>Load</b>(표마다 형식·범위·겹침) →
/// <b>PostLoad</b>(표 사이·표 밖과 맞춰 보기, 2차 가공). 틀리면 "파일:줄 열" 과 함께 <see cref="InvalidDataException"/>을 던지고
/// 전역은 그대로다. 표를 늘리면 Load 한 줄, PostLoad 한 줄, tables_ 등록 한 줄을 더한다.
/// </para>
/// </summary>
public sealed class GameData
{
    private static GameData? instance_;

    private readonly Dictionary<Type, object> tables_ = [];

    private GameData()
    {
    }

    /// <summary>Load 전에 부르면 던진다(null 을 돌려주지 않는다).</summary>
    public static GameData Instance => instance_ ?? throw new InvalidOperationException("GameData.Load 전에 Instance 를 불렀다");

    public static bool IsLoaded => instance_ is not null;

    /// <summary>
    /// 클라이언트 프로젝트(<c>Client/</c>) 옆의 <c>Data/</c>. Godot 의 res:// 밖이라 절대 경로로 연다 -- 저장소에서 바로 띄우는
    /// 확인용 클라이언트라 내보내기(export)는 생각하지 않는다.
    /// </summary>
    public static string DefaultDir =>
        Path.GetFullPath(Path.Combine(ProjectSettings.GlobalizePath("res://"), "..", "Data"));

    /// <summary>levels.csv 전체(경험치 막대·"Lv 3  50 / 350" 글자). Load 전에 부르면 던진다.</summary>
    public static LevelTable Levels => Instance.levels_ ?? throw new InvalidOperationException("levels.csv 를 읽지 않았다");

    private LevelTable? levels_;

    /// <summary>zones.csv(→ <see cref="ZoneLayout"/>), monsters.csv, skills.csv, classes.csv, levels.csv.</summary>
    public static void Load(string dataDir)
    {
        // Load: 표마다 따로.
        ZoneLayout.Load(CsvTable.Load(Path.Combine(dataDir, "zones.csv")));
        var monsters = MonsterTable.Load(CsvTable.Load(Path.Combine(dataDir, "monsters.csv")));
        var skills = SkillTable.Load(CsvTable.Load(Path.Combine(dataDir, "skills.csv")));
        var classes = ClassTable.Load(CsvTable.Load(Path.Combine(dataDir, "classes.csv")));
        var levels = LevelTable.Load(CsvTable.Load(Path.Combine(dataDir, "levels.csv")));

        // PostLoad: 다 읽은 뒤. **전역에 반영하는 ZoneLayout.PostLoad 를 맨 끝에** 둔다 -- 앞의 검사가 던지면 전역은 그대로다
        // (ZoneLayout.Load 는 대기 칸 pending_ 만 채우고 -- 다음 Load 가 덮는다 -- PostLoad 도 검사를 다 끝낸 뒤에야 전역을 바꾼다).
        monsters.PostLoad(model => ResourceLoader.Exists($"res://Assets/Models/{model}.glb"));
        classes.PostLoad(skills, model => ResourceLoader.Exists($"res://Assets/Models/{model}.glb"));
        ZoneLayout.PostLoad();

        var data = new GameData();
        data.tables_[typeof(ZoneLayout.Zone)] = ZoneLayout.Rows;
        data.tables_[typeof(MonsterLook)] = monsters.Rows;
        data.tables_[typeof(ClassSpec)] = classes.Rows;
        data.tables_[typeof(SkillSpec)] = skills.Rows;
        data.tables_[typeof(LevelSpec)] = levels.Rows;
        data.levels_ = levels;
        instance_ = data;
    }

    public TRow? Get<TRow>(uint key)
        where TRow : struct, IDataRow =>
        Table<TRow>().TryGetValue(key, out var row) ? row : null;

    public IEnumerable<TRow> GetAll<TRow>()
        where TRow : struct, IDataRow =>
        Table<TRow>().Values;

    private IReadOnlyDictionary<uint, TRow> Table<TRow>()
        where TRow : struct, IDataRow =>
        tables_.TryGetValue(typeof(TRow), out var table)
            ? (IReadOnlyDictionary<uint, TRow>)table
            : throw new InvalidOperationException($"GameData 에 없는 표다: {typeof(TRow).Name}");
}
