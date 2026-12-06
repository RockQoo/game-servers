namespace GameClient.Net;

/// <summary>서버 <c>Common::ECharacterClass</c>. 로그인 패킷·DB(<c>players.class_id</c>)·플레이어 출현의 variant 에 실린다.</summary>
public enum CharacterClass : byte
{
    /// <summary>로그인 요청에서 "고르지 않았다". 없는 이름이면 서버가 <see cref="ErrorText.ClassRequired"/>로 고르라고 답한다.</summary>
    None = 0,
    Knight = 1,
    Mage = 2,
}

/// <summary>
/// 직업 한 줄(classes.csv). <c>GameData.Instance.Get&lt;ClassSpec&gt;(id)</c>. 기술은 skills.csv id 로 적고(skills 열 "1|2|3"),
/// <see cref="ClassTable.PostLoad"/>가 그 줄 수치(<see cref="SkillSpec"/>, <b>서버 판정과 같은 값</b>)를 채운다.
/// </summary>
/// <param name="Skills">이 직업이 쓰는 기술(1~4개, 키 1·2·3·4 순서, 첫 번째가 기본 공격). 다른 기술을 보내면 서버가 UnknownSkill 로 거절한다.</param>
public readonly record struct ClassSpec(
    CharacterClass Id, string Key, string Name, string Model, int MaxHp, float MoveSpeed, IReadOnlyList<SkillSpec> Skills) : IDataRow
{
    // Key(문자열 열 knight·mage)와 이름이 겹쳐 표 찾기 열은 명시적으로 구현한다.
    uint IDataRow.Key => (uint)Id;

    public SkillSpec BasicAttack => Skills[0];
}

/// <summary>
/// 저장소 <c>Data/classes.csv</c>. <b>서버(ZoneServer <c>ClassTable</c>)와 같은 파일, 같은 검사</b>를 한다 -- 표와 코드(<see cref="CharacterClass"/>)가
/// 어긋나면(코드에 없는 id, id 와 다른 key, 빠진 직업) 서버처럼 뜨지 않는다. Godot 을 모르는 코드라 StressBot 도 같이 쓴다.
/// <list type="bullet">
/// <item><see cref="Load"/>: 줄마다 형식·범위, id 겹침, key, 직업이 다 있나</item>
/// <item><see cref="PostLoad"/>: 표 사이·밖과 맞춰 보기 -- 기술 id 가 skills.csv 에 있나(수치를 채운다), 모델 파일이 있나(클라이언트만)</item>
/// </list>
/// </summary>
public sealed class ClassTable
{
    /// <summary>서버 <c>Common::kMaxPlayerMoveSpeed</c>(경계 너머 사거리 여유의 전제).</summary>
    public const float MaxMoveSpeed = 30f;

    /// <summary>서버 <c>Common::kMaxClassSkills</c>.</summary>
    public const int MaxSkills = 4;

    // 서버 Common::kClassKeys 와 같은 목록. 직업을 늘릴 때 같이 고칠 곳(서버 코드·csv·DB CHECK·여기)은 Server/Common/Src/CharacterClass.h 맨 위.
    private static readonly Dictionary<CharacterClass, string> Keys = new()
    {
        [CharacterClass.Knight] = "knight",
        [CharacterClass.Mage] = "mage",
    };

    private readonly Dictionary<uint, ClassSpec> classes_ = [];
    private readonly Dictionary<uint, string> where_ = [];
    private readonly Dictionary<uint, (string Where, byte[] Ids)> skillRefs_ = [];

    /// <summary>id → 줄. <c>GameData</c>가 <c>Get&lt;ClassSpec&gt;</c>으로 내준다.</summary>
    public IReadOnlyDictionary<uint, ClassSpec> Rows => classes_;

    public static ClassTable Load(CsvTable table)
    {
        var result = new ClassTable();
        foreach (var row in table.Rows)
        {
            var id = (CharacterClass)row.Int("id", 1, 255);
            if (!Keys.TryGetValue(id, out var expectedKey))
            {
                throw new InvalidDataException($"{row.Where("id")} 코드에 없는 직업 id {(int)id}");
            }

            var key = row.Text("key");
            if (key != expectedKey)
            {
                throw new InvalidDataException($"{row.Where("key")} id {(int)id} 의 key 는 '{expectedKey}' 여야 한다: '{key}'");
            }

            if (result.classes_.ContainsKey((uint)id))
            {
                throw new InvalidDataException($"{row.Where("id")} id {(int)id} 가 겹친다");
            }

            result.classes_[(uint)id] = new ClassSpec(
                id, key, row.Text("name"), row.Text("model"), row.Int("hp", 1, 100_000), row.Float("move_speed", 1f, MaxMoveSpeed), []);
            result.where_[(uint)id] = row.Where("model");
            result.skillRefs_[(uint)id] = (row.Where("skills"), ParseSkillIds(row));
        }

        foreach (var (id, key) in Keys.Where(pair => !result.classes_.ContainsKey((uint)pair.Key)))
        {
            throw new InvalidDataException($"{table.Name} 직업 '{key}'(id {(int)id}) 줄이 없다");
        }

        return result;
    }

    // skills 열: skills.csv id 를 | 로 1~4개("1|2|3|7"). 형식만 본다 -- 그 id 가 표에 있는지는 PostLoad.
    private static byte[] ParseSkillIds(CsvTable.Row row)
    {
        var ids = new List<byte>();
        foreach (var part in row.Text("skills").Split('|'))
        {
            if (!byte.TryParse(part, out var id) || id is 0 or SkillTable.MonsterAttackSkill)
            {
                throw new InvalidDataException($"{row.Where("skills")} 기술 id 가 아니다: '{part}'(1~254 를 | 로 구분)");
            }

            if (ids.Contains(id))
            {
                throw new InvalidDataException($"{row.Where("skills")} 기술 {id} 가 두 번 있다");
            }

            ids.Add(id);
        }

        if (ids.Count is 0 or > MaxSkills)
        {
            throw new InvalidDataException($"{row.Where("skills")} 기술은 1~{MaxSkills}개다: {ids.Count}개");
        }

        return [.. ids];
    }

    /// <summary>표 사이: 기술 id 가 skills.csv 에 있나(있으면 수치를 채운다), 모델 파일이 있나(클라이언트만).</summary>
    /// <param name="modelExists">모델 이름이 실제 파일로 있는지. 봇은 null(모델을 보지 않는다).</param>
    public void PostLoad(SkillTable skills, Func<string, bool>? modelExists)
    {
        foreach (var (id, (where, ids)) in skillRefs_)
        {
            var list = new List<SkillSpec>();
            foreach (var skillId in ids)
            {
                list.Add(skills.Rows.TryGetValue(skillId, out var skill)
                    ? skill
                    : throw new InvalidDataException($"{where} skills.csv 에 없는 기술 {skillId}"));

                // 첫 칸은 기본 공격(대상에게 쓰는 기술)이다. 자기 효과를 두면 기본 공격이 없어진다(서버와 같은 검사, 리뷰 C1-05).
                if (list.Count == 1 && skill.IsSelf)
                {
                    throw new InvalidDataException($"{where} 첫 기술(기본 공격)은 자기 효과(self)일 수 없다: {skillId}");
                }
            }

            classes_[id] = classes_[id] with { Skills = list };
        }

        skillRefs_.Clear();
        foreach (var spec in classes_.Values.Where(spec => modelExists is not null && !modelExists(spec.Model)))
        {
            throw new InvalidDataException($"{where_[(uint)spec.Id]} 모델 '{spec.Model}' 이 없다(Client/Assets/Models/{spec.Model}.glb)");
        }
    }
}
