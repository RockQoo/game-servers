namespace GameClient.Net;

// 행 ClassSpec 과 ClassTable 읽기는 Shared/Schema/game-data.yml 에서 생성된다(Gen/GameData.cs). 여기는 훅만.

/// <summary><see cref="Skills"/>는 <see cref="ClassTable.PostLoad"/>가 채운다(서버 판정과 같은 수치).</summary>
public readonly partial record struct ClassSpec
{
    /// <summary>키 1·2·3·4 순서, 첫 번째가 기본 공격. 다른 기술을 보내면 서버가 UnknownSkill 로 거절한다.</summary>
    public IReadOnlyList<SkillSpec> Skills { get; init; } = [];

    public SkillSpec BasicAttack => Skills[0];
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
    };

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
            var classSkills = new List<SkillSpec>();
            foreach (var skillId in row.SkillIds)
            {
                classSkills.Add(skills.Find(skillId) is { } skill
                    ? skill
                    : throw new InvalidDataException($"{Where(index, "skills")} skills.csv 에 없는 기술 {skillId}"));

                // 첫 칸은 기본 공격이라 자기 효과를 두면 대상에게 쓸 기본 공격이 없어진다(서버와 같은 검사).
                if (classSkills.Count == 1 && classSkills[0].IsSelf)
                {
                    throw new InvalidDataException(
                        $"{Where(index, "skills")} 첫 기술(기본 공격)은 자기 효과(self)일 수 없다: {skillId}");
                }
            }

            Replace(index, row with { Skills = classSkills });
        }
    }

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
