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
/// 직업 한 줄(classes.csv). <c>GameData.Instance.Get&lt;ClassSpec&gt;(id)</c>. 기본 공격 수치는 <b>서버 판정과 같은 값</b>이다 --
/// 판정은 서버가 하고, 클라이언트·봇은 사거리 밖·쿨다운 중처럼 보내 봐야 거절될 요청을 미리 거르는 데만 쓴다.
/// </summary>
/// <param name="Attack">이 직업이 쓰는 유일한 기술. 다른 기술을 보내면 서버가 UnknownSkill 로 거절한다.</param>
public readonly record struct ClassSpec(
    CharacterClass Id, string Key, string Name, string Model, int MaxHp, float MoveSpeed,
    Skill Attack, float AttackRange, double AttackCooldown, int AttackDamage) : IDataRow
{
    // Key(문자열 열 knight·mage)와 이름이 겹쳐 표 찾기 열은 명시적으로 구현한다.
    uint IDataRow.Key => (uint)Id;

    /// <summary>"근거리"·"원거리" -- 화면 문구용.</summary>
    public string AttackName => Attack == Skill.Melee ? "근거리" : "원거리";
}

/// <summary>
/// 저장소 <c>Data/classes.csv</c>. <b>서버(ZoneServer <c>ClassTable</c>)와 같은 파일, 같은 검사</b>를 한다 -- 표와 코드(<see cref="CharacterClass"/>)가
/// 어긋나면(코드에 없는 id, id 와 다른 key, 빠진 직업) 서버처럼 뜨지 않는다. Godot 을 모르는 코드라 StressBot 도 같이 쓴다.
/// <list type="bullet">
/// <item><see cref="Load"/>: 줄마다 형식·범위, id 겹침, key, 직업이 다 있나</item>
/// <item><see cref="PostLoad"/>: 표 밖과 맞춰 보기 -- 모델 파일이 있나(클라이언트만, 봇은 부르지 않는다)</item>
/// </list>
/// </summary>
public sealed class ClassTable
{
    /// <summary>서버 <c>Common::kMaxPlayerMoveSpeed</c>(경계 너머 사거리 여유의 전제).</summary>
    public const float MaxMoveSpeed = 30f;

    /// <summary>서버 <c>Common::kMaxPlayerAttackRange</c>와 같은 식(시야 한 칸 25 - 고스트 여유 3 = 22, 판정 순간 경계 너머 공격자가 대상의 Near 안인 거리).</summary>
    public const float MaxAttackRange = ZoneLayout.AoiCellSize - Skills.GhostRangeSlack;

    // 서버 Common::kClassKeys 와 같은 목록. 직업을 늘릴 때 같이 고칠 곳(서버 코드·csv·DB CHECK·여기)은 Server/Common/Src/CharacterClass.h 맨 위.
    private static readonly Dictionary<CharacterClass, string> Keys = new()
    {
        [CharacterClass.Knight] = "knight",
        [CharacterClass.Mage] = "mage",
    };

    private readonly Dictionary<uint, ClassSpec> classes_ = [];
    private readonly Dictionary<uint, string> where_ = [];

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

            var attack = row.Text("attack") switch
            {
                "melee" => Skill.Melee,
                "ranged" => Skill.Ranged,
                var text => throw new InvalidDataException($"{row.Where("attack")} 모르는 기본 공격: '{text}'(melee·ranged)"),
            };
            result.classes_[(uint)id] = new ClassSpec(
                id, key, row.Text("name"), row.Text("model"), row.Int("hp", 1, 100_000), row.Float("move_speed", 1f, MaxMoveSpeed),
                attack, row.Float("attack_range", 0.5f, MaxAttackRange), row.Int("attack_cooldown_ms", 50, 60_000) / 1000.0,
                row.Int("attack_damage", 0, 100_000));
            result.where_[(uint)id] = row.Where("model");
        }

        foreach (var (id, key) in Keys.Where(pair => !result.classes_.ContainsKey((uint)pair.Key)))
        {
            throw new InvalidDataException($"{table.Name} 직업 '{key}'(id {(int)id}) 줄이 없다");
        }

        return result;
    }

    /// <param name="modelExists">모델 이름이 실제 파일로 있는지.</param>
    public void PostLoad(Func<string, bool> modelExists)
    {
        foreach (var spec in classes_.Values.Where(spec => !modelExists(spec.Model)))
        {
            throw new InvalidDataException($"{where_[(uint)spec.Id]} 모델 '{spec.Model}' 이 없다(Client/Assets/Models/{spec.Model}.glb)");
        }
    }
}
