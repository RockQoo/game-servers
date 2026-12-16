namespace GameClient.Net;

// 행 ClassSpec 과 ClassTable 읽기는 Shared/Schema/game-data.yml 에서 생성된다(Gen/GameData.cs). 여기는 훅만.

/// <summary>기술 목록은 <see cref="ClassTable.PostLoad"/>가 채운다(서버 판정과 같은 수치).</summary>
public readonly partial record struct ClassSpec
{
    /// <summary>기본 공격 연타 단계(basic_skills). 서버는 연타 순서를 보지 않고 단계마다 쿨다운만 본다.</summary>
    public IReadOnlyList<SkillSpec> BasicSkills { get; init; } = [];

    /// <summary>퀵슬롯 기술(skills).</summary>
    public IReadOnlyList<SkillSpec> QuickSkills { get; init; } = [];

    /// <summary>
    /// StressBot 이 고르는 기술(봇 단계 전까지): 기본 공격 첫 단계, 퀵슬롯 앞 두 기술(self 제외), 반사 처치(self).
    /// 클라이언트 화면은 좌클릭(BasicSkills)과 퀵슬롯(QuickSkills)을 쓴다. 이 목록 밖 기술도 직업 기술이면 서버가 받는다.
    /// </summary>
    public IReadOnlyList<SkillSpec> Skills { get; init; } = [];

    public SkillSpec BasicAttack => BasicSkills[0];
}

/// <summary>
/// 서버(ZoneServer <c>ClassTable</c>)와 같은 파일·같은 검사다: 표와 <see cref="CharacterClass"/>가 어긋나면 서버처럼 뜨지 않는다.
/// Godot 을 모르는 코드라 StressBot 도 같이 쓴다.
/// </summary>
public sealed partial class ClassTable
{
    // 서버 Common::kECharacterClassNames(생성, 값 이름의 snake_case)와 같은 목록. 직업을 늘릴 때 같이 고칠 곳은
    // Src/Server/Common/Src/CharacterClass.h 맨 위.
    private static readonly Dictionary<CharacterClass, string> s_keys = new()
    {
        [CharacterClass.Knight] = "knight",
        [CharacterClass.Mage] = "mage",
        [CharacterClass.Archer] = "archer",
    };

    // Skills 에 넣는 퀵슬롯 기술 수
    private const Int32 TemporaryQuickKeys = 2;

    private partial void OnLoaded(CsvTable table)
    {
        for (var index = 0; index < _rows.Count; index++)
        {
            var row = _rows[index];
            if (!s_keys.TryGetValue(row.Id, out var expectedKey))
            {
                throw new InvalidDataException($"{Where(index, "id")} 코드에 없는 직업 id {(Int32)row.Id}");
            }

            if (row.Key != expectedKey)
            {
                throw new InvalidDataException(
                    $"{Where(index, "key")} id {(Int32)row.Id} 의 key 는 '{expectedKey}' 여야 한다: '{row.Key}'");
            }
        }

        foreach (var (id, key) in s_keys.Where(pair => !_byKey.ContainsKey((UInt32)pair.Key)))
        {
            throw new InvalidDataException($"{table.Name} 직업 '{key}'(id {(Int32)id}) 줄이 없다");
        }
    }

    /// <summary>GameData 의 ref 검사 뒤에 부른다.</summary>
    public void PostLoad(SkillTable skills)
    {
        for (var index = 0; index < _rows.Count; index++)
        {
            var row = _rows[index];
            var basicSkills = BasicSkillsOf(skills, index, row);
            var quickSkills = QuickSkillsOf(skills, index, row);
            List<SkillSpec> keys =
                [basicSkills[0], .. quickSkills.Where(skill => !skill.IsSelf).Take(TemporaryQuickKeys)];
            keys.AddRange(quickSkills.Where(skill => skill.Effect == SkillEffect.ReflectKill).Take(1));
            Replace(index, row with { BasicSkills = basicSkills, QuickSkills = quickSkills, Skills = keys });
        }
    }

    private List<SkillSpec> BasicSkillsOf(SkillTable skills, Int32 index, ClassSpec row)
    {
        var basicSkills = new List<SkillSpec>();
        foreach (var skillId in row.BasicSkillIds)
        {
            var skill = FindSkill(skills, index, "basic_skills", skillId);
            // 기본 공격은 대상에게 쓰는 기술이다. 자기 효과를 두면 기본 공격이 없어진다(서버와 같은 검사).
            if (skill.IsSelf)
            {
                throw new InvalidDataException(
                    $"{Where(index, "basic_skills")} 기본 공격은 자기 효과(self)일 수 없다: {skillId}");
            }

            basicSkills.Add(skill);
        }

        return basicSkills;
    }

    private List<SkillSpec> QuickSkillsOf(SkillTable skills, Int32 index, ClassSpec row)
    {
        var quickSkills = new List<SkillSpec>();
        foreach (var skillId in row.SkillIds)
        {
            if (row.BasicSkillIds.Contains(skillId))
            {
                throw new InvalidDataException(
                    $"{Where(index, "skills")} 기본 공격(basic_skills)에 있는 기술을 퀵슬롯에 또 두었다: {skillId}");
            }

            quickSkills.Add(FindSkill(skills, index, "skills", skillId));
        }

        return quickSkills;
    }

    private SkillSpec FindSkill(SkillTable skills, Int32 index, string column, Byte skillId) =>
        skills.Find(skillId) is { } skill
            ? skill
            : throw new InvalidDataException($"{Where(index, column)} skills.csv 에 없는 기술 {skillId}");

    /// <summary>클라이언트만(<c>GameData.Verify</c>).</summary>
    public void CheckModels(Func<string, bool> modelExists)
    {
        for (var index = 0; index < _rows.Count; index++)
        {
            var spec = _rows[index];
            if (!modelExists(spec.Model))
            {
                throw new InvalidDataException(
                    $"{Where(index, "model")} 모델 '{spec.Model}' 이 없다(Src/Client/Assets/Models/{spec.Model}.glb)");
            }
        }
    }
}
