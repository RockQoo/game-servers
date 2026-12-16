// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/game-data.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
using System.Globalization;

namespace GameClient.Net;

public static partial class ZoneLayout
{
    /// <summary>zones.csv 한 줄(csv 그대로, 읽기 전용).</summary>
    /// <param name="Id">id(1~10000): 1부터(0 = 존 없음 예약값)</param>
    /// <param name="Name">name: 화면 이름(클라이언트 HUD·지도)</param>
    /// <param name="Column">column(0~63): 격자의 열(0부터, 왼쪽이 0)</param>
    /// <param name="Row">row(0~63): 격자의 행(0부터, 위쪽이 0)</param>
    /// <param name="Size">size(AoiCellSize~10000): 한 변 길이(월드 단위). 모든 존이 같고 시야 칸의 배수</param>
    /// <param name="Server">server(1~64, 열이 없으면 1): 기본 실행 배치에서 이 존을 맡는 ZoneServer 번호(Scripts/start-servers.ps1 이 같은 번호끼리 한 프로세스로 띄운다, 클라이언트는 바닥·지도에 적는다). 서버는 읽지 않는다 -- 실제 담당은 실행 인자</param>
    /// <param name="Ground">ground(열이 없으면 #5e8f57): 바닥 색(#rrggbb, 클라이언트 바닥·지도). 열이 없으면 풀색</param>
    public readonly partial record struct Zone(
        uint Id,
        string Name,
        int Column,
        int Row,
        float Size,
        int Server,
        string Ground) : IDataRow
    {
        uint IDataRow.Key => (uint)Id;
    }
}

/// <summary>
/// Shared/Data/zones.csv.
/// 존 배치. 격자 칸(column·row, 행 0 이 위쪽 = y 가 큰 쪽)과 한 변 길이. 실행 인자의 담당 존 목록과 spawns.csv 의 zone 이 이 id 다.
/// 표 안 검사(OnLoaded): 같은 칸에 두 존, 존마다 다른 한 변, 시야 칸의 배수가 아닌 한 변, 빈 표, 격자의 빈 칸.
/// </summary>
public sealed partial class ZoneTable
{
    private readonly List<ZoneLayout.Zone> _rows = [];
    private readonly List<int> _lines = [];
    private readonly Dictionary<uint, ZoneLayout.Zone> _byKey = [];

    private ZoneTable(string name)
    {
        Name = name;
    }

    /// <summary>파일 이름(오류 문구용).</summary>
    public string Name { get; }

    /// <summary>행(csv 줄 순서).</summary>
    public IReadOnlyList<ZoneLayout.Zone> All => _rows;

    /// <summary>key → 행. <c>GameData</c>가 <c>Get&lt;T&gt;</c>으로 내준다.</summary>
    public IReadOnlyDictionary<uint, ZoneLayout.Zone> Rows => _byKey;

    public ZoneLayout.Zone? Find(uint key) => _byKey.TryGetValue(key, out var row) ? row : null;

    /// <summary>"zones.csv:3 열" -- csv 행 index 의 위치(사람 코드의 오류 문구 앞에 붙인다).</summary>
    public string Where(int index, string column) => $"{Name}:{_lines[index]} {column}";

    /// <summary>줄마다 형식·범위·열거형·목록·선택 열, 키 겹침 → OnLoaded(사람 코드). 틀리면 "파일:줄 열" 과 함께 던진다.</summary>
    public static ZoneTable Load(CsvTable table)
    {
        var result = new ZoneTable(table.Name);
        foreach (var line in table.Rows)
        {
            var row = new ZoneLayout.Zone(
                (uint)line.Int("id", 1, 10000),
                line.Text("name"),
                line.Int("column", 0, 63),
                line.Int("row", 0, 63),
                line.Float("size", ZoneLayout.AoiCellSize, 10000.0f),
                !table.HasColumn("server") ? 1 : line.Int("server", 1, 64),
                !table.HasColumn("ground") ? "#5e8f57" : line.Text("ground"));
            if (!result._byKey.TryAdd((uint)row.Id, row))
            {
                throw new InvalidDataException($"{line.Where("id")} 존 {row.Id} 이 겹친다");
            }

            result._rows.Add(row);
            result._lines.Add(line.Line);
        }

        result.OnLoaded(table);
        return result;
    }

    /// <summary>사람 코드: Load 끝(표 안 특수 검사, 공개 타입 만들기).</summary>
    private partial void OnLoaded(CsvTable table);

    /// <summary>사람 코드(PostLoad)가 파생 값을 채운 행으로 바꾼다(같은 key).</summary>
    private void Replace(int index, ZoneLayout.Zone row)
    {
        _rows[index] = row;
        _byKey[(uint)row.Id] = row;
    }
}

/// <summary>monsters.csv 한 줄(csv 그대로, 읽기 전용).</summary>
/// <param name="Id">id(1~255): 출현 통지 variant(지우거나 다른 종류에 다시 쓰지 않는다)</param>
/// <param name="Name">name: 화면 이름</param>
/// <param name="Model">model: Src/Client/Assets/Models/&lt;model&gt;.glb (클라이언트가 파일이 있나 본다)</param>
/// <param name="Height">height(0.1~20): 화면 키(이름표 높이)</param>
/// <param name="Ai">ai(열이 없으면 Melee): 행동 트리(열이 없는 옛 표는 melee). 봇은 dummy 를 때리지 않는다</param>
public readonly partial record struct MonsterLook(
    byte Id,
    string Name,
    string Model,
    float Height,
    MonsterAi Ai) : IDataRow
{
    uint IDataRow.Key => (uint)Id;
}

/// <summary>
/// Shared/Data/monsters.csv.
/// 몬스터 종류. id 는 출현 통지의 variant 로 가고 클라이언트가 같은 id 로 이름·모델·키를 고른다.
/// 서버 공개 타입은 MonsterSpec(PostLoad 가 area_skill 을 skills.csv 수치로 채운다), 클라이언트는 행 MonsterLook 그대로.
/// </summary>
public sealed partial class MonsterTable
{
    private readonly List<MonsterLook> _rows = [];
    private readonly List<int> _lines = [];
    private readonly Dictionary<uint, MonsterLook> _byKey = [];

    private MonsterTable(string name)
    {
        Name = name;
    }

    /// <summary>파일 이름(오류 문구용).</summary>
    public string Name { get; }

    /// <summary>행(csv 줄 순서).</summary>
    public IReadOnlyList<MonsterLook> All => _rows;

    /// <summary>key → 행. <c>GameData</c>가 <c>Get&lt;T&gt;</c>으로 내준다.</summary>
    public IReadOnlyDictionary<uint, MonsterLook> Rows => _byKey;

    public MonsterLook? Find(uint key) => _byKey.TryGetValue(key, out var row) ? row : null;

    /// <summary>"monsters.csv:3 열" -- csv 행 index 의 위치(사람 코드의 오류 문구 앞에 붙인다).</summary>
    public string Where(int index, string column) => $"{Name}:{_lines[index]} {column}";

    /// <summary>줄마다 형식·범위·열거형·목록·선택 열, 키 겹침. 틀리면 "파일:줄 열" 과 함께 던진다.</summary>
    public static MonsterTable Load(CsvTable table)
    {
        var result = new MonsterTable(table.Name);
        foreach (var line in table.Rows)
        {
            var row = new MonsterLook(
                (byte)line.Int("id", 1, 255),
                line.Text("name"),
                line.Text("model"),
                line.Float("height", 0.1f, 20.0f),
                !table.HasColumn("ai") ? MonsterAi.Melee : ReadMonstersAi(line));
            if (!result._byKey.TryAdd((uint)row.Id, row))
            {
                throw new InvalidDataException($"{line.Where("id")} id {row.Id} 가 겹친다");
            }

            result._rows.Add(row);
            result._lines.Add(line.Line);
        }

        return result;
    }

    /// <summary>사람 코드(PostLoad)가 파생 값을 채운 행으로 바꾼다(같은 key).</summary>
    private void Replace(int index, MonsterLook row)
    {
        _rows[index] = row;
        _byKey[(uint)row.Id] = row;
    }

    // ai: melee·ranged·coward·pack·patrol·boss·dummy
    private static MonsterAi ReadMonstersAi(CsvTable.Row line) => line.Text("ai") switch
    {
        "melee" => MonsterAi.Melee,
        "ranged" => MonsterAi.Ranged,
        "coward" => MonsterAi.Coward,
        "pack" => MonsterAi.Pack,
        "patrol" => MonsterAi.Patrol,
        "boss" => MonsterAi.Boss,
        "dummy" => MonsterAi.Dummy,
        var text => throw new InvalidDataException($"{line.Where("ai")} 모르는 ai: '{text}'(melee·ranged·coward·pack·patrol·boss·dummy)"),
    };
}

/// <summary>classes.csv 한 줄(csv 그대로, 읽기 전용).</summary>
/// <param name="Id">id(1~255)</param>
/// <param name="Key">key: 코드의 직업 이름(knight·mage·archer). id 와 어긋나면 뜨지 않는다</param>
/// <param name="Name">name: 화면 이름</param>
/// <param name="Model">model: 캐릭터 모델 Src/Client/Assets/Models/&lt;model&gt;.glb</param>
/// <param name="MaxHp">hp(1~100000): 최대 HP</param>
/// <param name="MoveSpeed">move_speed(1~MaxPlayerMoveSpeed): 이동 속도(단위/초). 상한은 경계 너머 사거리 여유의 전제</param>
/// <param name="MaxMp">max_mp(0~100000, 열이 없으면 0): 최대 MP(레벨 1, levels.csv mp_pct 를 곱한다). 열이 없거나 0 이면 MP 를 쓰지 않는다(기술 mp_cost 를 보지 않는다)</param>
/// <param name="HpRegen">hp_regen(0~100000, 열이 없으면 0): 자연 회복 한 번에 차는 HP(주기는 zone.cfg regen.interval_ms). 열이 없으면 0</param>
/// <param name="MpRegen">mp_regen(0~100000, 열이 없으면 0): 자연 회복 한 번에 차는 MP. 열이 없으면 0</param>
/// <param name="BasicSkillIds">basic_skills(항목 1~254, 1~MaxClassBasicSkills개, | 로 구분, skills.csv 의 id): 기본 공격(좌클릭) 연타 단계(skills.csv id, | 로 1~MaxClassBasicSkills개, 단계 순서). 하나면 연타 없이 그 기술만</param>
/// <param name="SkillIds">skills(항목 1~254, 0~MaxClassSkills개, | 로 구분, skills.csv 의 id): 퀵슬롯에 올릴 수 있는 기술(skills.csv id, | 로 0~MaxClassSkills개, 기술 창 순서). 비면 기술 없는 직업(궁수)</param>
public readonly partial record struct ClassSpec(
    CharacterClass Id,
    string Key,
    string Name,
    string Model,
    int MaxHp,
    float MoveSpeed,
    int MaxMp,
    int HpRegen,
    int MpRegen,
    IReadOnlyList<byte> BasicSkillIds,
    IReadOnlyList<byte> SkillIds) : IDataRow
{
    uint IDataRow.Key => (uint)Id;
}

/// <summary>
/// Shared/Data/classes.csv.
/// 직업. id 는 Common::ECharacterClass 값(DB players.class_id·로그인 패킷·플레이어 출현 variant).
/// 표 안 검사(OnLoaded): key 가 코드의 직업 이름과 맞나, 코드의 직업이 전부 있나. 표 사이(PostLoad): 기본 공격(basic_skills)은 self 금지,
/// 기본 공격과 퀵슬롯 기술이 겹치지 않나, 기술 수치 채우기.
/// </summary>
public sealed partial class ClassTable
{
    private readonly List<ClassSpec> _rows = [];
    private readonly List<int> _lines = [];
    private readonly Dictionary<uint, ClassSpec> _byKey = [];

    private ClassTable(string name)
    {
        Name = name;
    }

    /// <summary>파일 이름(오류 문구용).</summary>
    public string Name { get; }

    /// <summary>행(csv 줄 순서).</summary>
    public IReadOnlyList<ClassSpec> All => _rows;

    /// <summary>key → 행. <c>GameData</c>가 <c>Get&lt;T&gt;</c>으로 내준다.</summary>
    public IReadOnlyDictionary<uint, ClassSpec> Rows => _byKey;

    public ClassSpec? Find(uint key) => _byKey.TryGetValue(key, out var row) ? row : null;

    /// <summary>"classes.csv:3 열" -- csv 행 index 의 위치(사람 코드의 오류 문구 앞에 붙인다).</summary>
    public string Where(int index, string column) => $"{Name}:{_lines[index]} {column}";

    /// <summary>줄마다 형식·범위·열거형·목록·선택 열, 키 겹침 → OnLoaded(사람 코드). 틀리면 "파일:줄 열" 과 함께 던진다.</summary>
    public static ClassTable Load(CsvTable table)
    {
        var result = new ClassTable(table.Name);
        foreach (var line in table.Rows)
        {
            var row = new ClassSpec(
                ReadClassesId(line),
                line.Text("key"),
                line.Text("name"),
                line.Text("model"),
                line.Int("hp", 1, 100000),
                line.Float("move_speed", 1.0f, ClassTable.MaxMoveSpeed),
                !table.HasColumn("max_mp") ? 0 : line.Int("max_mp", 0, 100000),
                !table.HasColumn("hp_regen") ? 0 : line.Int("hp_regen", 0, 100000),
                !table.HasColumn("mp_regen") ? 0 : line.Int("mp_regen", 0, 100000),
                ReadClassesBasicSkills(line),
                ReadClassesSkills(line));
            if (!result._byKey.TryAdd((uint)row.Id, row))
            {
                throw new InvalidDataException($"{line.Where("id")} id {(int)row.Id} 가 겹친다");
            }

            result._rows.Add(row);
            result._lines.Add(line.Line);
        }

        result.OnLoaded(table);
        return result;
    }

    /// <summary>사람 코드: Load 끝(표 안 특수 검사, 공개 타입 만들기).</summary>
    private partial void OnLoaded(CsvTable table);

    /// <summary>사람 코드(PostLoad)가 파생 값을 채운 행으로 바꾼다(같은 key).</summary>
    private void Replace(int index, ClassSpec row)
    {
        _rows[index] = row;
        _byKey[(uint)row.Id] = row;
    }

    // id: 숫자(ECharacterClass 값)
    private static CharacterClass ReadClassesId(CsvTable.Row line)
    {
        var value = line.Int("id", 1, 255);
        return value is 1 or 2 or 3
            ? (CharacterClass)value
            : throw new InvalidDataException($"{line.Where("id")} 코드에 없는 직업 id {value}(CharacterClass 에 먼저 더한다)");
    }

    // basic_skills: | 로 구분한 목록
    private static IReadOnlyList<byte> ReadClassesBasicSkills(CsvTable.Row line)
    {
        var items = new List<byte>();
        var text = line.Text("basic_skills");
        foreach (var part in text.Length == 0 ? [] : text.Split('|'))
        {
            if (!int.TryParse(part, NumberStyles.Integer, CultureInfo.InvariantCulture, out var value) || value < 1 || value > 254)
            {
                throw new InvalidDataException($"{line.Where("basic_skills")} 기본 공격 id 가 아니다: '{part}'(1~254 를 | 로 구분)");
            }

            var item = (byte)value;
            if (items.Contains(item))
            {
                throw new InvalidDataException($"{line.Where("basic_skills")} 기본 공격 {value} 가 두 번 있다");
            }

            items.Add(item);
        }

        if (items.Count < 1 || items.Count > ClassTable.MaxBasicSkills)
        {
            throw new InvalidDataException($"{line.Where("basic_skills")} 기본 공격은 1~{ClassTable.MaxBasicSkills}개다: {items.Count}개");
        }

        return items;
    }

    // skills: | 로 구분한 목록
    private static IReadOnlyList<byte> ReadClassesSkills(CsvTable.Row line)
    {
        var items = new List<byte>();
        var text = line.Text("skills");
        foreach (var part in text.Length == 0 ? [] : text.Split('|'))
        {
            if (!int.TryParse(part, NumberStyles.Integer, CultureInfo.InvariantCulture, out var value) || value < 1 || value > 254)
            {
                throw new InvalidDataException($"{line.Where("skills")} 기술 id 가 아니다: '{part}'(1~254 를 | 로 구분)");
            }

            var item = (byte)value;
            if (items.Contains(item))
            {
                throw new InvalidDataException($"{line.Where("skills")} 기술 {value} 가 두 번 있다");
            }

            items.Add(item);
        }

        if (items.Count < 0 || items.Count > ClassTable.MaxSkills)
        {
            throw new InvalidDataException($"{line.Where("skills")} 기술은 0~{ClassTable.MaxSkills}개다: {items.Count}개");
        }

        return items;
    }
}

/// <summary>skills.csv 한 줄(csv 그대로, 읽기 전용). 쓰는 곳은 공개 타입 SkillSpec(사람 코드가 이 행으로 만든다).</summary>
/// <param name="Id">id(1~254)</param>
/// <param name="Key">key: 로그 이름</param>
/// <param name="Name">name: 화면 이름</param>
/// <param name="Shape">shape: single·circle·fan·line·chain·self</param>
/// <param name="Origin">origin: 원의 중심 self·target(single 은 target, fan·line·chain 은 self)</param>
/// <param name="Range">range(0~100)</param>
/// <param name="Size">size(0~100)</param>
/// <param name="AngleDeg">angle(0~360): fan 전체 각(도)</param>
/// <param name="Width">width(0~100): line 전체 폭</param>
/// <param name="CastMs">cast_ms(0~10000)</param>
/// <param name="CooldownMs">cooldown_ms(50~60000)</param>
/// <param name="Damage">damage(0~100000)</param>
/// <param name="ProjectileSpeed">projectile_speed(0~1000)</param>
/// <param name="MaxTargets">max_targets(1~16)</param>
/// <param name="Effect">effect(열이 없으면 None, 빈 칸이면 None): self 기술의 효과(열이 없거나 비면 none)</param>
/// <param name="DurationMs">duration_ms(0~600000, 열이 없으면 0): self 효과의 지속 시간(열이 없으면 0)</param>
/// <param name="MpCost">mp_cost(0~10000, 열이 없으면 0): 쓸 때 깎이는 MP(모자라면 NotEnoughMp 로 거절). 몬스터는 MP 가 없어 보지 않는다. 열이 없으면 0</param>
/// <param name="Clip">clip(열이 없으면 , 빈 칸이면 ): 쓸 때 트는 모델 동작(Tools/Polyfork/models.json 의 클립 이름). "a|b" 면 모델에 있는 첫 것, 없거나 비면 attack. 클라이언트만 읽는다</param>
/// <param name="HitTimesMs">hit_times_ms(항목 0~5000, 1~MaxSkillHits개, | 로 구분): 동작을 시작하고(시전이 끝난 때, 시전이 없으면 요청 순간) 타격마다 닿는 시각(ms, | 로 1~MaxSkillHits개, 커지는 순서). 서버는 그 시각마다 그때 모양 안의 대상을 다시 찾아 판정하고(한 대상은 그 대상), 클라이언트는 첫 값을 동작의 닿는 순간으로 쓴다(0 이면 클립 길이로 어림). self 기술은 타격이 없어 0 하나(점멸은 사라지는 때 하나)</param>
/// <param name="Count">count(1~8, 열이 없으면 1): 직선 투사체(line + projectile_speed)는 한 타격에 쏘는 개수(spread_deg 로 부채꼴), 연쇄(chain)는 맞는 대상 수(첫 대상 포함). 그 밖은 1. 열이 없으면 1</param>
/// <param name="SpreadDeg">spread_deg(0~180, 열이 없으면 0): 직선 투사체 여러 개(count &gt; 1)가 퍼지는 전체 각(도). 보는 방향 가운데로 고르게. 열이 없으면 0</param>
/// <param name="ChainRange">chain_range(0~30, 열이 없으면 0): 연쇄(chain)가 앞 대상에서 다음 대상으로 튀는 거리. chain 만. 열이 없으면 0</param>
/// <param name="CasterMove">caster_move(열이 없으면 None, 빈 칸이면 None): 기술이 시전자를 옮기는 방식(none·lunge·charge·blink). 열이 없거나 비면 none</param>
/// <param name="MoveDistance">move_distance(0~40, 열이 없으면 0): 시전자를 옮기는 거리(caster_move 가 none 이 아니면 0 보다 크다). 열이 없으면 0</param>
/// <param name="MoveFromMs">move_from_ms(0~5000, 열이 없으면 0): 동작 시작부터 이동을 그리기 시작하는 때(ms). 서버는 요청 순간 옮기고 이 값은 그리기·접촉 타격 시각 셈에만 쓴다. 열이 없으면 0</param>
/// <param name="MoveToMs">move_to_ms(0~5000, 열이 없으면 0): 동작 시작부터 이동이 끝나는 때(ms, move_from_ms 이상). 열이 없으면 0</param>
/// <param name="Fx">fx(열이 없으면 , 빈 칸이면 ): 연출 이름(클라이언트만, Game/Fx/SkillFx.cs 가 아는 이름). 직선 투사체 knife·axe·spear·bolt, 레이 arrow, 범위 fireball·meteor·ice_spear·frost_breath·pull, chain_lightning, blink. 비면 동작·불꽃만</param>
/// <param name="HitStopMs">hit_stop_ms(0~500, 열이 없으면 50): 내가 때리거나 맞은 타격의 히트스톱(실제 시간 ms, 클라이언트만). 열이 없으면 50</param>
/// <param name="Shake">shake(0~1, 열이 없으면 0.06): 내가 때린 타격의 화면 흔들림 폭(m, 클라이언트만). 열이 없으면 0.06</param>
/// <param name="Tint">tint(열이 없으면 , 빈 칸이면 ): 연출 색(#rrggbb, 클라이언트만). 비면 주황</param>
public readonly partial record struct SkillRow(
    byte Id,
    string Key,
    string Name,
    SkillShape Shape,
    SkillOrigin Origin,
    float Range,
    float Size,
    float AngleDeg,
    float Width,
    long CastMs,
    long CooldownMs,
    int Damage,
    float ProjectileSpeed,
    byte MaxTargets,
    SkillEffect Effect,
    long DurationMs,
    int MpCost,
    string Clip,
    IReadOnlyList<int> HitTimesMs,
    byte Count,
    float SpreadDeg,
    float ChainRange,
    SkillMove CasterMove,
    float MoveDistance,
    int MoveFromMs,
    int MoveToMs,
    string Fx,
    int HitStopMs,
    float Shake,
    string Tint) : IDataRow
{
    uint IDataRow.Key => (uint)Id;
}

/// <summary>
/// Shared/Data/skills.csv.
/// 기술. id 는 공격 요청·결과 통지에 실린다(255 는 몬스터 기본 공격 예약 -- 1~254).
/// 표 안 검사(OnLoaded): 모양마다 맞는 열 조합·닿는 곳 상한(ValidateSkill / SkillTable.Validate) 뒤 공개 타입 SkillSpec 을 만든다.
/// </summary>
public sealed partial class SkillTable
{
    private readonly List<SkillRow> _rows = [];
    private readonly List<int> _lines = [];
    private readonly Dictionary<uint, SkillRow> _byKey = [];
    private readonly List<SkillSpec> _specs = [];
    private readonly Dictionary<uint, SkillSpec> _specByKey = [];

    private SkillTable(string name)
    {
        Name = name;
    }

    /// <summary>파일 이름(오류 문구용).</summary>
    public string Name { get; }

    /// <summary>공개 타입 SkillSpec(사람 코드가 OnLoaded 에서 <see cref="AddSpec"/>으로 채운다), 채운 순서.</summary>
    public IReadOnlyList<SkillSpec> All => _specs;

    /// <summary>key → 공개 타입. <c>GameData</c>가 <c>Get&lt;T&gt;</c>으로 내준다.</summary>
    public IReadOnlyDictionary<uint, SkillSpec> Rows => _specByKey;

    /// <summary>key → csv 행.</summary>
    public IReadOnlyDictionary<uint, SkillRow> RowsByKey => _byKey;

    public SkillSpec? Find(uint key) => _specByKey.TryGetValue(key, out var spec) ? spec : null;

    public SkillRow? FindRow(uint key) => _byKey.TryGetValue(key, out var row) ? row : null;

    /// <summary>"skills.csv:3 열" -- csv 행 index 의 위치(사람 코드의 오류 문구 앞에 붙인다).</summary>
    public string Where(int index, string column) => $"{Name}:{_lines[index]} {column}";

    /// <summary>줄마다 형식·범위·열거형·목록·선택 열, 키 겹침 → OnLoaded(사람 코드). 틀리면 "파일:줄 열" 과 함께 던진다.</summary>
    public static SkillTable Load(CsvTable table)
    {
        var result = new SkillTable(table.Name);
        foreach (var line in table.Rows)
        {
            var row = new SkillRow(
                (byte)line.Int("id", 1, 254),
                line.Text("key"),
                line.Text("name"),
                ReadSkillsShape(line),
                ReadSkillsOrigin(line),
                line.Float("range", 0.0f, 100.0f),
                line.Float("size", 0.0f, 100.0f),
                line.Float("angle", 0.0f, 360.0f),
                line.Float("width", 0.0f, 100.0f),
                (long)line.Int("cast_ms", 0, 10000),
                (long)line.Int("cooldown_ms", 50, 60000),
                line.Int("damage", 0, 100000),
                line.Float("projectile_speed", 0.0f, 1000.0f),
                (byte)line.Int("max_targets", 1, 16),
                !table.HasColumn("effect") ? SkillEffect.None : line.Text("effect").Length == 0 ? SkillEffect.None : ReadSkillsEffect(line),
                !table.HasColumn("duration_ms") ? (long)0 : (long)line.Int("duration_ms", 0, 600000),
                !table.HasColumn("mp_cost") ? 0 : line.Int("mp_cost", 0, 10000),
                !table.HasColumn("clip") ? "" : line.Text("clip").Length == 0 ? "" : line.Text("clip"),
                ReadSkillsHitTimesMs(line),
                !table.HasColumn("count") ? (byte)1 : (byte)line.Int("count", 1, 8),
                !table.HasColumn("spread_deg") ? 0.0f : line.Float("spread_deg", 0.0f, 180.0f),
                !table.HasColumn("chain_range") ? 0.0f : line.Float("chain_range", 0.0f, 30.0f),
                !table.HasColumn("caster_move") ? SkillMove.None : line.Text("caster_move").Length == 0 ? SkillMove.None : ReadSkillsCasterMove(line),
                !table.HasColumn("move_distance") ? 0.0f : line.Float("move_distance", 0.0f, 40.0f),
                !table.HasColumn("move_from_ms") ? 0 : line.Int("move_from_ms", 0, 5000),
                !table.HasColumn("move_to_ms") ? 0 : line.Int("move_to_ms", 0, 5000),
                !table.HasColumn("fx") ? "" : line.Text("fx").Length == 0 ? "" : line.Text("fx"),
                !table.HasColumn("hit_stop_ms") ? 50 : line.Int("hit_stop_ms", 0, 500),
                !table.HasColumn("shake") ? 0.06f : line.Float("shake", 0.0f, 1.0f),
                !table.HasColumn("tint") ? "" : line.Text("tint").Length == 0 ? "" : line.Text("tint"));
            if (!result._byKey.TryAdd((uint)row.Id, row))
            {
                throw new InvalidDataException($"{line.Where("id")} id {row.Id} 가 겹친다");
            }

            result._rows.Add(row);
            result._lines.Add(line.Line);
        }

        result.OnLoaded(table);
        return result;
    }

    /// <summary>사람 코드: Load 끝(표 안 특수 검사, 공개 타입 만들기).</summary>
    private partial void OnLoaded(CsvTable table);

    /// <summary>사람 코드가 공개 타입을 채운다(key 는 IDataRow.Key).</summary>
    private void AddSpec(SkillSpec spec)
    {
        _specs.Add(spec);
        _specByKey[((IDataRow)spec).Key] = spec;
    }

    // shape: single·circle·fan·line·self·chain
    private static SkillShape ReadSkillsShape(CsvTable.Row line) => line.Text("shape") switch
    {
        "single" => SkillShape.Single,
        "circle" => SkillShape.Circle,
        "fan" => SkillShape.Fan,
        "line" => SkillShape.Line,
        "self" => SkillShape.Self,
        "chain" => SkillShape.Chain,
        var text => throw new InvalidDataException($"{line.Where("shape")} 모르는 모양: '{text}'(single·circle·fan·line·self·chain)"),
    };

    // origin: self·target
    private static SkillOrigin ReadSkillsOrigin(CsvTable.Row line) => line.Text("origin") switch
    {
        "self" => SkillOrigin.Self,
        "target" => SkillOrigin.Target,
        var text => throw new InvalidDataException($"{line.Where("origin")} 모르는 중심: '{text}'(self·target)"),
    };

    // effect: none·reflect_kill
    private static SkillEffect ReadSkillsEffect(CsvTable.Row line) => line.Text("effect") switch
    {
        "none" => SkillEffect.None,
        "reflect_kill" => SkillEffect.ReflectKill,
        var text => throw new InvalidDataException($"{line.Where("effect")} 모르는 효과: '{text}'(none·reflect_kill)"),
    };

    // hit_times_ms: | 로 구분한 목록
    private static IReadOnlyList<int> ReadSkillsHitTimesMs(CsvTable.Row line)
    {
        var items = new List<int>();
        var text = line.Text("hit_times_ms");
        foreach (var part in text.Length == 0 ? [] : text.Split('|'))
        {
            if (!int.TryParse(part, NumberStyles.Integer, CultureInfo.InvariantCulture, out var value) || value < 0 || value > 5000)
            {
                throw new InvalidDataException($"{line.Where("hit_times_ms")} 타격 시각 값이 아니다: '{part}'(0~5000 를 | 로 구분)");
            }

            var item = (int)value;
            items.Add(item);
        }

        if (items.Count < 1 || items.Count > SkillTable.MaxHits)
        {
            throw new InvalidDataException($"{line.Where("hit_times_ms")} 타격 시각은 1~{SkillTable.MaxHits}개다: {items.Count}개");
        }

        return items;
    }

    // caster_move: none·lunge·charge·blink
    private static SkillMove ReadSkillsCasterMove(CsvTable.Row line) => line.Text("caster_move") switch
    {
        "none" => SkillMove.None,
        "lunge" => SkillMove.Lunge,
        "charge" => SkillMove.Charge,
        "blink" => SkillMove.Blink,
        var text => throw new InvalidDataException($"{line.Where("caster_move")} 모르는 시전자 이동: '{text}'(none·lunge·charge·blink)"),
    };
}

/// <summary>levels.csv 한 줄(csv 그대로, 읽기 전용).</summary>
/// <param name="Level">level(1~255)</param>
/// <param name="ExpToNext">exp_to_next(0~100000000): 다음 레벨까지 모을 경험치(0 = 최대 레벨, 마지막 줄만)</param>
/// <param name="HpPct">hp_pct(1~10000)</param>
/// <param name="AttackPct">attack_pct(1~10000)</param>
/// <param name="MpPct">mp_pct(1~10000, 열이 없으면 100): 직업 최대 MP(classes.csv max_mp) 에 곱하는 백분율. 레벨 1 은 100. 열이 없으면 100</param>
public readonly partial record struct LevelSpec(
    byte Level,
    int ExpToNext,
    int HpPct,
    int AttackPct,
    int MpPct) : IDataRow
{
    uint IDataRow.Key => (uint)Level;
}

/// <summary>
/// Shared/Data/levels.csv.
/// 레벨(직업 공통 백분율). 표 안 검사(OnLoaded): 1 부터 빈 칸 없이, 레벨 1 은 hp_pct·attack_pct 100, exp_to_next 는 마지막 줄만 0.
/// </summary>
public sealed partial class LevelTable
{
    private readonly List<LevelSpec> _rows = [];
    private readonly List<int> _lines = [];
    private readonly Dictionary<uint, LevelSpec> _byKey = [];

    private LevelTable(string name)
    {
        Name = name;
    }

    /// <summary>파일 이름(오류 문구용).</summary>
    public string Name { get; }

    /// <summary>행(csv 줄 순서).</summary>
    public IReadOnlyList<LevelSpec> All => _rows;

    /// <summary>key → 행. <c>GameData</c>가 <c>Get&lt;T&gt;</c>으로 내준다.</summary>
    public IReadOnlyDictionary<uint, LevelSpec> Rows => _byKey;

    public LevelSpec? Find(uint key) => _byKey.TryGetValue(key, out var row) ? row : null;

    /// <summary>"levels.csv:3 열" -- csv 행 index 의 위치(사람 코드의 오류 문구 앞에 붙인다).</summary>
    public string Where(int index, string column) => $"{Name}:{_lines[index]} {column}";

    /// <summary>줄마다 형식·범위·열거형·목록·선택 열, 키 겹침 → OnLoaded(사람 코드). 틀리면 "파일:줄 열" 과 함께 던진다.</summary>
    public static LevelTable Load(CsvTable table)
    {
        var result = new LevelTable(table.Name);
        foreach (var line in table.Rows)
        {
            var row = new LevelSpec(
                (byte)line.Int("level", 1, 255),
                line.Int("exp_to_next", 0, 100000000),
                line.Int("hp_pct", 1, 10000),
                line.Int("attack_pct", 1, 10000),
                !table.HasColumn("mp_pct") ? 100 : line.Int("mp_pct", 1, 10000));
            if (!result._byKey.TryAdd((uint)row.Level, row))
            {
                throw new InvalidDataException($"{line.Where("level")} 레벨 {row.Level} 이 겹친다");
            }

            result._rows.Add(row);
            result._lines.Add(line.Line);
        }

        result.OnLoaded(table);
        return result;
    }

    /// <summary>사람 코드: Load 끝(표 안 특수 검사, 공개 타입 만들기).</summary>
    private partial void OnLoaded(CsvTable table);

    /// <summary>사람 코드(PostLoad)가 파생 값을 채운 행으로 바꾼다(같은 key).</summary>
    private void Replace(int index, LevelSpec row)
    {
        _rows[index] = row;
        _byKey[(uint)row.Level] = row;
    }
}

/// <summary>props.csv 한 줄(csv 그대로, 읽기 전용).</summary>
/// <param name="Id">id(1~1000000): 줄 번호(1부터, 생성기가 매긴다)</param>
/// <param name="Zone">zone(1~10000, zones.csv 의 id)</param>
/// <param name="Model">model: Src/Client/Assets/Models/&lt;model&gt;.glb (클라이언트가 파일이 있나 본다)</param>
/// <param name="X">x(0~100000): 존 왼쪽 아래에서 잰 거리(월드 단위, spawns.csv 와 같다)</param>
/// <param name="Y">y(0~100000)</param>
/// <param name="Angle">angle(0~360, 열이 없으면 0): 세로축 회전(도)</param>
public readonly partial record struct PropPlacement(
    uint Id,
    uint Zone,
    string Model,
    float X,
    float Y,
    float Angle) : IDataRow
{
    uint IDataRow.Key => (uint)Id;
}

/// <summary>
/// Shared/Data/props.csv.
/// 존 바닥에 세우는 소품(클라이언트만, 서버는 읽지 않는다 -- 충돌·길막기 없음). polyfork 소품이라 실제 크기 그대로 세운다.
/// 원본은 Tools/ZoneLayout/build-layout.mjs 가 spawns.csv 와 같이 만든다(무리 중심에 테마 소품).
/// </summary>
public sealed partial class PropTable
{
    private readonly List<PropPlacement> _rows = [];
    private readonly List<int> _lines = [];
    private readonly Dictionary<uint, PropPlacement> _byKey = [];

    private PropTable(string name)
    {
        Name = name;
    }

    /// <summary>파일 이름(오류 문구용).</summary>
    public string Name { get; }

    /// <summary>행(csv 줄 순서).</summary>
    public IReadOnlyList<PropPlacement> All => _rows;

    /// <summary>key → 행. <c>GameData</c>가 <c>Get&lt;T&gt;</c>으로 내준다.</summary>
    public IReadOnlyDictionary<uint, PropPlacement> Rows => _byKey;

    public PropPlacement? Find(uint key) => _byKey.TryGetValue(key, out var row) ? row : null;

    /// <summary>"props.csv:3 열" -- csv 행 index 의 위치(사람 코드의 오류 문구 앞에 붙인다).</summary>
    public string Where(int index, string column) => $"{Name}:{_lines[index]} {column}";

    /// <summary>줄마다 형식·범위·열거형·목록·선택 열, 키 겹침. 틀리면 "파일:줄 열" 과 함께 던진다.</summary>
    public static PropTable Load(CsvTable table)
    {
        var result = new PropTable(table.Name);
        foreach (var line in table.Rows)
        {
            var row = new PropPlacement(
                (uint)line.Int("id", 1, 1000000),
                (uint)line.Int("zone", 1, 10000),
                line.Text("model"),
                line.Float("x", 0.0f, 100000.0f),
                line.Float("y", 0.0f, 100000.0f),
                !table.HasColumn("angle") ? 0.0f : line.Float("angle", 0.0f, 360.0f));
            if (!result._byKey.TryAdd((uint)row.Id, row))
            {
                throw new InvalidDataException($"{line.Where("id")} 소품 {row.Id} 이 겹친다");
            }

            result._rows.Add(row);
            result._lines.Add(line.Line);
        }

        return result;
    }

    /// <summary>사람 코드(PostLoad)가 파생 값을 채운 행으로 바꾼다(같은 key).</summary>
    private void Replace(int index, PropPlacement row)
    {
        _rows[index] = row;
        _byKey[(uint)row.Id] = row;
    }
}

/// <summary>items.csv 한 줄(csv 그대로, 읽기 전용).</summary>
/// <param name="Id">id(1~255)</param>
/// <param name="Name">name: 화면 이름</param>
/// <param name="ItemType">item_type: material·potion</param>
/// <param name="Stackable">stackable(0~1): 1 = 묶음으로 쌓인다(zone.cfg bag.max_stack 까지), 0 = 한 칸에 하나</param>
/// <param name="Atk">atk(0~100000, 열이 없으면 0): 공격력(장비 자리, 아직 쓰지 않는다)</param>
/// <param name="Def">def(0~100000, 열이 없으면 0): 방어력(장비 자리, 아직 쓰지 않는다)</param>
/// <param name="Hp">hp(0~100000): 먹으면 차는 HP(물약)</param>
/// <param name="Mp">mp(0~100000): 먹으면 차는 MP(물약)</param>
/// <param name="BuyPrice">buy_price(0~1000000000): 상점에서 사는 값(골드). 0 = 상점이 팔지 않는다</param>
/// <param name="SellPrice">sell_price(0~1000000000): 상점에 파는 값(골드)</param>
public readonly partial record struct ItemRow(
    ushort Id,
    string Name,
    ItemType ItemType,
    byte Stackable,
    int Atk,
    int Def,
    int Hp,
    int Mp,
    long BuyPrice,
    long SellPrice) : IDataRow
{
    uint IDataRow.Key => (uint)Id;
}

/// <summary>
/// Shared/Data/items.csv.
/// 아이템(Docs/npc-shop.html). id 는 가방 묶음(ItemInfo::templateId)·DB items.item_type·룻 출현 variant(uint8 이라 255 까지)로 간다.
/// 깃털 1·털가죽 2·발톱 3 은 예전 EItemType 값 그대로다(지우거나 다른 아이템에 다시 쓰지 않는다).
/// 표 안 검사(OnLoaded): 사는 값이 있으면 파는 값보다 커야 한다(사서 바로 팔아 남지 않게), 물약은 hp·mp 중 하나가 있어야 한다.
/// </summary>
public sealed partial class ItemTable
{
    private readonly List<ItemRow> _rows = [];
    private readonly List<int> _lines = [];
    private readonly Dictionary<uint, ItemRow> _byKey = [];

    private ItemTable(string name)
    {
        Name = name;
    }

    /// <summary>파일 이름(오류 문구용).</summary>
    public string Name { get; }

    /// <summary>행(csv 줄 순서).</summary>
    public IReadOnlyList<ItemRow> All => _rows;

    /// <summary>key → 행. <c>GameData</c>가 <c>Get&lt;T&gt;</c>으로 내준다.</summary>
    public IReadOnlyDictionary<uint, ItemRow> Rows => _byKey;

    public ItemRow? Find(uint key) => _byKey.TryGetValue(key, out var row) ? row : null;

    /// <summary>"items.csv:3 열" -- csv 행 index 의 위치(사람 코드의 오류 문구 앞에 붙인다).</summary>
    public string Where(int index, string column) => $"{Name}:{_lines[index]} {column}";

    /// <summary>줄마다 형식·범위·열거형·목록·선택 열, 키 겹침 → OnLoaded(사람 코드). 틀리면 "파일:줄 열" 과 함께 던진다.</summary>
    public static ItemTable Load(CsvTable table)
    {
        var result = new ItemTable(table.Name);
        foreach (var line in table.Rows)
        {
            var row = new ItemRow(
                (ushort)line.Int("id", 1, 255),
                line.Text("name"),
                ReadItemsItemType(line),
                (byte)line.Int("stackable", 0, 1),
                !table.HasColumn("atk") ? 0 : line.Int("atk", 0, 100000),
                !table.HasColumn("def") ? 0 : line.Int("def", 0, 100000),
                line.Int("hp", 0, 100000),
                line.Int("mp", 0, 100000),
                (long)line.Int("buy_price", 0, 1000000000),
                (long)line.Int("sell_price", 0, 1000000000));
            if (!result._byKey.TryAdd((uint)row.Id, row))
            {
                throw new InvalidDataException($"{line.Where("id")} id {row.Id} 가 겹친다");
            }

            result._rows.Add(row);
            result._lines.Add(line.Line);
        }

        result.OnLoaded(table);
        return result;
    }

    /// <summary>사람 코드: Load 끝(표 안 특수 검사, 공개 타입 만들기).</summary>
    private partial void OnLoaded(CsvTable table);

    /// <summary>사람 코드(PostLoad)가 파생 값을 채운 행으로 바꾼다(같은 key).</summary>
    private void Replace(int index, ItemRow row)
    {
        _rows[index] = row;
        _byKey[(uint)row.Id] = row;
    }

    // item_type: none·material·potion
    private static ItemType ReadItemsItemType(CsvTable.Row line) => line.Text("item_type") switch
    {
        "none" => ItemType.None,
        "material" => ItemType.Material,
        "potion" => ItemType.Potion,
        var text => throw new InvalidDataException($"{line.Where("item_type")} 모르는 아이템 분류: '{text}'(none·material·potion)"),
    };
}

/// <summary>npcs.csv 한 줄(csv 그대로, 읽기 전용).</summary>
/// <param name="Id">id(1~10000): C2ZNpcShopBuy 의 npcId</param>
/// <param name="Zone">zone(1~10000, zones.csv 의 id)</param>
/// <param name="X">x(0~100000): 존 왼쪽 아래에서 잰 거리(spawns.csv·props.csv 와 같은 기준)</param>
/// <param name="Y">y(0~100000)</param>
/// <param name="Angle">angle(0~360, 열이 없으면 0): 보는 방향(도, 세로축)</param>
/// <param name="Role">role: shop(상점)·villager(마을 사람)</param>
/// <param name="Name">name(열이 없으면 ): 머리 위 이름</param>
/// <param name="Model">model(열이 없으면 ): Src/Client/Assets/Models/&lt;model&gt;.glb</param>
/// <param name="Wander">wander(0~100, 열이 없으면 0): 마을 사람이 걷는 둘레 반지름(0 = 제자리)</param>
public readonly partial record struct NpcRow(
    ushort Id,
    uint Zone,
    float X,
    float Y,
    float Angle,
    NpcRole Role,
    string Name,
    string Model,
    float Wander) : IDataRow
{
    uint IDataRow.Key => (uint)Id;
}

/// <summary>
/// Shared/Data/npcs.csv.
/// NPC(Docs/npc-shop.html). 원본은 Tools/ZoneLayout/build-layout.mjs(마을 가판대 옆 상점 주인과 마을 사람)다.
/// 서버는 상점(role shop)의 자리로 거리를 본다. 마을 사람(villager)은 클라이언트만 그린다(서버 유닛이 아니다).
/// </summary>
public sealed partial class NpcTable
{
    private readonly List<NpcRow> _rows = [];
    private readonly List<int> _lines = [];
    private readonly Dictionary<uint, NpcRow> _byKey = [];

    private NpcTable(string name)
    {
        Name = name;
    }

    /// <summary>파일 이름(오류 문구용).</summary>
    public string Name { get; }

    /// <summary>행(csv 줄 순서).</summary>
    public IReadOnlyList<NpcRow> All => _rows;

    /// <summary>key → 행. <c>GameData</c>가 <c>Get&lt;T&gt;</c>으로 내준다.</summary>
    public IReadOnlyDictionary<uint, NpcRow> Rows => _byKey;

    public NpcRow? Find(uint key) => _byKey.TryGetValue(key, out var row) ? row : null;

    /// <summary>"npcs.csv:3 열" -- csv 행 index 의 위치(사람 코드의 오류 문구 앞에 붙인다).</summary>
    public string Where(int index, string column) => $"{Name}:{_lines[index]} {column}";

    /// <summary>줄마다 형식·범위·열거형·목록·선택 열, 키 겹침. 틀리면 "파일:줄 열" 과 함께 던진다.</summary>
    public static NpcTable Load(CsvTable table)
    {
        var result = new NpcTable(table.Name);
        foreach (var line in table.Rows)
        {
            var row = new NpcRow(
                (ushort)line.Int("id", 1, 10000),
                (uint)line.Int("zone", 1, 10000),
                line.Float("x", 0.0f, 100000.0f),
                line.Float("y", 0.0f, 100000.0f),
                !table.HasColumn("angle") ? 0.0f : line.Float("angle", 0.0f, 360.0f),
                ReadNpcsRole(line),
                !table.HasColumn("name") ? "" : line.Text("name"),
                !table.HasColumn("model") ? "" : line.Text("model"),
                !table.HasColumn("wander") ? 0.0f : line.Float("wander", 0.0f, 100.0f));
            if (!result._byKey.TryAdd((uint)row.Id, row))
            {
                throw new InvalidDataException($"{line.Where("id")} id {row.Id} 가 겹친다");
            }

            result._rows.Add(row);
            result._lines.Add(line.Line);
        }

        return result;
    }

    /// <summary>사람 코드(PostLoad)가 파생 값을 채운 행으로 바꾼다(같은 key).</summary>
    private void Replace(int index, NpcRow row)
    {
        _rows[index] = row;
        _byKey[(uint)row.Id] = row;
    }

    // role: none·shop·villager
    private static NpcRole ReadNpcsRole(CsvTable.Row line) => line.Text("role") switch
    {
        "none" => NpcRole.None,
        "shop" => NpcRole.Shop,
        "villager" => NpcRole.Villager,
        var text => throw new InvalidDataException($"{line.Where("role")} 모르는 역할: '{text}'(none·shop·villager)"),
    };
}

/// <summary>npc_shop_items.csv 한 줄(csv 그대로, 읽기 전용).</summary>
/// <param name="Id">id(1~10000): 줄 번호(1부터)</param>
/// <param name="NpcId">npc_id(1~10000, npcs.csv 의 id)</param>
/// <param name="ItemId">item_id(1~255, items.csv 의 id)</param>
public readonly partial record struct NpcShopItemRow(
    ushort Id,
    ushort NpcId,
    ushort ItemId) : IDataRow
{
    uint IDataRow.Key => (uint)Id;
}

/// <summary>
/// Shared/Data/npc_shop_items.csv.
/// 상점 품목(NPC 마다 파는 아이템, 한 줄 = 품목 하나). id 는 줄 번호다(C# 표가 키로 찾는다). 품목이 몇 개뿐이라 쓰는 쪽은 GetAll 로 훑는다.
/// 표 안 검사(OnLoaded): 같은 NPC 에 같은 아이템 두 번. 표 사이(PostLoad): NPC 가 상점(role shop)인가, 아이템의 사는 값(buy_price)이 있는가.
/// </summary>
public sealed partial class NpcShopTable
{
    private readonly List<NpcShopItemRow> _rows = [];
    private readonly List<int> _lines = [];
    private readonly Dictionary<uint, NpcShopItemRow> _byKey = [];

    private NpcShopTable(string name)
    {
        Name = name;
    }

    /// <summary>파일 이름(오류 문구용).</summary>
    public string Name { get; }

    /// <summary>행(csv 줄 순서).</summary>
    public IReadOnlyList<NpcShopItemRow> All => _rows;

    /// <summary>key → 행. <c>GameData</c>가 <c>Get&lt;T&gt;</c>으로 내준다.</summary>
    public IReadOnlyDictionary<uint, NpcShopItemRow> Rows => _byKey;

    public NpcShopItemRow? Find(uint key) => _byKey.TryGetValue(key, out var row) ? row : null;

    /// <summary>"npc_shop_items.csv:3 열" -- csv 행 index 의 위치(사람 코드의 오류 문구 앞에 붙인다).</summary>
    public string Where(int index, string column) => $"{Name}:{_lines[index]} {column}";

    /// <summary>줄마다 형식·범위·열거형·목록·선택 열, 키 겹침. 틀리면 "파일:줄 열" 과 함께 던진다.</summary>
    public static NpcShopTable Load(CsvTable table)
    {
        var result = new NpcShopTable(table.Name);
        foreach (var line in table.Rows)
        {
            var row = new NpcShopItemRow(
                (ushort)line.Int("id", 1, 10000),
                (ushort)line.Int("npc_id", 1, 10000),
                (ushort)line.Int("item_id", 1, 255));
            if (!result._byKey.TryAdd((uint)row.Id, row))
            {
                throw new InvalidDataException($"{line.Where("id")} 상점 품목 {row.Id} 이 겹친다");
            }

            result._rows.Add(row);
            result._lines.Add(line.Line);
        }

        return result;
    }

    /// <summary>사람 코드(PostLoad)가 파생 값을 채운 행으로 바꾼다(같은 key).</summary>
    private void Replace(int index, NpcShopItemRow row)
    {
        _rows[index] = row;
        _byKey[(uint)row.Id] = row;
    }
}

/// <summary>training_areas.csv 한 줄(csv 그대로, 읽기 전용).</summary>
/// <param name="Id">id(1~10000): 줄 번호(1부터)</param>
/// <param name="Zone">zone(1~10000, zones.csv 의 id)</param>
/// <param name="X">x(0~100000): 가운데. 존 왼쪽 아래에서 잰 거리(spawns.csv 와 같은 기준)</param>
/// <param name="Y">y(0~100000)</param>
/// <param name="HalfWidth">half_width(1~100000): 가운데에서 왼쪽·오른쪽 끝까지</param>
/// <param name="HalfHeight">half_height(1~100000): 가운데에서 위·아래 끝까지</param>
public readonly partial record struct TrainingAreaRow(
    ushort Id,
    uint Zone,
    float X,
    float Y,
    float HalfWidth,
    float HalfHeight) : IDataRow
{
    uint IDataRow.Key => (uint)Id;
}

/// <summary>
/// Shared/Data/training_areas.csv.
/// 훈련장(마을의 허수아비 자리). 이 사각형 안에서 맞은 플레이어는 HP 가 바닥나도 쓰러지지 않고 다시 찬다(서버 CombatResolver).
/// 가운데 + 반폭·반높이라 뒤집힌 사각형이 없다. 원본은 Tools/ZoneLayout/build-layout.mjs 다. 몇 줄뿐이라 쓰는 쪽은 GetAll 로 훑는다.
/// </summary>
public sealed partial class TrainingAreaTable
{
    private readonly List<TrainingAreaRow> _rows = [];
    private readonly List<int> _lines = [];
    private readonly Dictionary<uint, TrainingAreaRow> _byKey = [];

    private TrainingAreaTable(string name)
    {
        Name = name;
    }

    /// <summary>파일 이름(오류 문구용).</summary>
    public string Name { get; }

    /// <summary>행(csv 줄 순서).</summary>
    public IReadOnlyList<TrainingAreaRow> All => _rows;

    /// <summary>key → 행. <c>GameData</c>가 <c>Get&lt;T&gt;</c>으로 내준다.</summary>
    public IReadOnlyDictionary<uint, TrainingAreaRow> Rows => _byKey;

    public TrainingAreaRow? Find(uint key) => _byKey.TryGetValue(key, out var row) ? row : null;

    /// <summary>"training_areas.csv:3 열" -- csv 행 index 의 위치(사람 코드의 오류 문구 앞에 붙인다).</summary>
    public string Where(int index, string column) => $"{Name}:{_lines[index]} {column}";

    /// <summary>줄마다 형식·범위·열거형·목록·선택 열, 키 겹침. 틀리면 "파일:줄 열" 과 함께 던진다.</summary>
    public static TrainingAreaTable Load(CsvTable table)
    {
        var result = new TrainingAreaTable(table.Name);
        foreach (var line in table.Rows)
        {
            var row = new TrainingAreaRow(
                (ushort)line.Int("id", 1, 10000),
                (uint)line.Int("zone", 1, 10000),
                line.Float("x", 0.0f, 100000.0f),
                line.Float("y", 0.0f, 100000.0f),
                line.Float("half_width", 1.0f, 100000.0f),
                line.Float("half_height", 1.0f, 100000.0f));
            if (!result._byKey.TryAdd((uint)row.Id, row))
            {
                throw new InvalidDataException($"{line.Where("id")} 훈련장 {row.Id} 이 겹친다");
            }

            result._rows.Add(row);
            result._lines.Add(line.Line);
        }

        return result;
    }

    /// <summary>사람 코드(PostLoad)가 파생 값을 채운 행으로 바꾼다(같은 key).</summary>
    private void Replace(int index, TrainingAreaRow row)
    {
        _rows[index] = row;
        _byKey[(uint)row.Id] = row;
    }
}

/// <summary>
/// 데이터 테이블 모음(전역 하나, Shared/Schema/game-data.yml 의 표마다 속성 하나). 쓰는 곳은 GameData.Instance.Get&lt;행 타입&gt;(id) / GetAll&lt;행 타입&gt;() --
/// 읽기 전용 행(record struct 값), 없으면 null. 행 타입 하나 = 표 하나(공개 타입 spec 과 csv 행 둘 다), 없는 표는 던진다.
/// Load: 표마다 Load(형식·범위·키 겹침 + OnLoaded) → ref 검사 → PostLoad(사람 코드, Net/GameData.cs) → Verify(클라이언트만, 표 밖과 맞춰 보기)
/// → 전역에 둔다. 틀리면 "파일:줄 열" 과 함께 InvalidDataException 을 던지고 전역은 그대로다. Godot 을 모르는 코드라 StressBot·ClientTests 도 같이 쓴다.
/// </summary>
public sealed partial class GameData
{
    private static GameData? s_instance;

    private readonly Dictionary<Type, object> _tables = [];

    private GameData(ZoneTable zones, MonsterTable monsters, ClassTable classes, SkillTable skills, LevelTable levels, PropTable props, ItemTable items, NpcTable npcs, NpcShopTable npcShopItems, TrainingAreaTable trainingAreas)
    {
        ZoneTable = zones;
        MonsterTable = monsters;
        ClassTable = classes;
        SkillTable = skills;
        LevelTable = levels;
        PropTable = props;
        ItemTable = items;
        NpcTable = npcs;
        NpcShopTable = npcShopItems;
        TrainingAreaTable = trainingAreas;
    }

    /// <summary>Load 전에 부르면 던진다(null 을 돌려주지 않는다).</summary>
    public static GameData Instance => s_instance ?? throw new InvalidOperationException("GameData.Load 전에 Instance 를 불렀다");

    public static bool IsLoaded => s_instance is not null;

    /// <summary>zones.csv.</summary>
    public ZoneTable ZoneTable { get; }

    /// <summary>monsters.csv.</summary>
    public MonsterTable MonsterTable { get; }

    /// <summary>classes.csv.</summary>
    public ClassTable ClassTable { get; }

    /// <summary>skills.csv.</summary>
    public SkillTable SkillTable { get; }

    /// <summary>levels.csv.</summary>
    public LevelTable LevelTable { get; }

    /// <summary>props.csv.</summary>
    public PropTable PropTable { get; }

    /// <summary>items.csv.</summary>
    public ItemTable ItemTable { get; }

    /// <summary>npcs.csv.</summary>
    public NpcTable NpcTable { get; }

    /// <summary>npc_shop_items.csv.</summary>
    public NpcShopTable NpcShopTable { get; }

    /// <summary>training_areas.csv.</summary>
    public TrainingAreaTable TrainingAreaTable { get; }

    /// <summary>dataDir 의 zones.csv·monsters.csv·classes.csv·skills.csv·levels.csv·props.csv·items.csv·npcs.csv·npc_shop_items.csv·training_areas.csv 를 읽어 전역에 둔다. 틀리면 던지고 전역은 그대로다.</summary>
    public static void Load(string dataDir) => s_instance = Read(file => CsvTable.Load(Path.Combine(dataDir, file)));

    /// <summary>전역에 두지 않고 읽기만 한다(테스트). open = csv 파일 이름 → 표.</summary>
    public static GameData Read(Func<string, CsvTable> open)
    {
        var data = new GameData(ZoneTable.Load(open("zones.csv")), MonsterTable.Load(open("monsters.csv")), ClassTable.Load(open("classes.csv")), SkillTable.Load(open("skills.csv")), LevelTable.Load(open("levels.csv")), PropTable.Load(open("props.csv")), ItemTable.Load(open("items.csv")), NpcTable.Load(open("npcs.csv")), NpcShopTable.Load(open("npc_shop_items.csv")), TrainingAreaTable.Load(open("training_areas.csv")));
        data.CheckRefs();
        data.PostLoad();
        data.Verify();
        data._tables[typeof(ZoneLayout.Zone)] = data.ZoneTable.Rows;
        data._tables[typeof(MonsterLook)] = data.MonsterTable.Rows;
        data._tables[typeof(ClassSpec)] = data.ClassTable.Rows;
        data._tables[typeof(SkillSpec)] = data.SkillTable.Rows;
        data._tables[typeof(SkillRow)] = data.SkillTable.RowsByKey;
        data._tables[typeof(LevelSpec)] = data.LevelTable.Rows;
        data._tables[typeof(PropPlacement)] = data.PropTable.Rows;
        data._tables[typeof(ItemRow)] = data.ItemTable.Rows;
        data._tables[typeof(NpcRow)] = data.NpcTable.Rows;
        data._tables[typeof(NpcShopItemRow)] = data.NpcShopTable.Rows;
        data._tables[typeof(TrainingAreaRow)] = data.TrainingAreaTable.Rows;
        return data;
    }

    public TRow? Get<TRow>(uint key)
        where TRow : struct, IDataRow =>
        Table<TRow>().TryGetValue(key, out var row) ? row : null;

    public IEnumerable<TRow> GetAll<TRow>()
        where TRow : struct, IDataRow =>
        Table<TRow>().Values;

    /// <summary>사람 코드(Net/GameData.cs): 표의 PostLoad 를 다른 표가 기대는 순서대로 부른다.</summary>
    private partial void PostLoad();

    /// <summary>표 밖과 맞춰 보기(모델 파일 등). 클라이언트(Game/GameData.cs)만 구현하고, 봇·테스트에는 없다.</summary>
    partial void Verify();

    // 열의 ref(다른 표의 키에 있어야 한다). PostLoad 전에 본다.
    private void CheckRefs()
    {
        var classesRows = ClassTable.All;
        for (var index = 0; index < classesRows.Count; index++)
        {
            var row = classesRows[index];
            foreach (var item in row.BasicSkillIds)
            {
                if (SkillTable.FindRow((uint)item) is null)
                {
                    throw new InvalidDataException($"{ClassTable.Where(index, "basic_skills")} skills.csv 에 없는 기술 {item}");
                }
            }
            foreach (var item in row.SkillIds)
            {
                if (SkillTable.FindRow((uint)item) is null)
                {
                    throw new InvalidDataException($"{ClassTable.Where(index, "skills")} skills.csv 에 없는 기술 {item}");
                }
            }
        }

        var propsRows = PropTable.All;
        for (var index = 0; index < propsRows.Count; index++)
        {
            var row = propsRows[index];
            if (ZoneTable.Find((uint)row.Zone) is null)
            {
                throw new InvalidDataException($"{PropTable.Where(index, "zone")} zones.csv 에 없는 존 {row.Zone}");
            }
        }

        var npcsRows = NpcTable.All;
        for (var index = 0; index < npcsRows.Count; index++)
        {
            var row = npcsRows[index];
            if (ZoneTable.Find((uint)row.Zone) is null)
            {
                throw new InvalidDataException($"{NpcTable.Where(index, "zone")} zones.csv 에 없는 존 {row.Zone}");
            }
        }

        var npcShopItemsRows = NpcShopTable.All;
        for (var index = 0; index < npcShopItemsRows.Count; index++)
        {
            var row = npcShopItemsRows[index];
            if (NpcTable.Find((uint)row.NpcId) is null)
            {
                throw new InvalidDataException($"{NpcShopTable.Where(index, "npc_id")} npcs.csv 에 없는 NPC {row.NpcId}");
            }
            if (ItemTable.Find((uint)row.ItemId) is null)
            {
                throw new InvalidDataException($"{NpcShopTable.Where(index, "item_id")} items.csv 에 없는 아이템 {row.ItemId}");
            }
        }

        var trainingAreasRows = TrainingAreaTable.All;
        for (var index = 0; index < trainingAreasRows.Count; index++)
        {
            var row = trainingAreasRows[index];
            if (ZoneTable.Find((uint)row.Zone) is null)
            {
                throw new InvalidDataException($"{TrainingAreaTable.Where(index, "zone")} zones.csv 에 없는 존 {row.Zone}");
            }
        }
    }

    private IReadOnlyDictionary<uint, TRow> Table<TRow>()
        where TRow : struct, IDataRow =>
        _tables.TryGetValue(typeof(TRow), out var table)
            ? (IReadOnlyDictionary<uint, TRow>)table
            : throw new InvalidOperationException($"GameData 에 없는 표다: {typeof(TRow).Name}");
}
