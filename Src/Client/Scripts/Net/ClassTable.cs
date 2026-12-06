namespace GameClient.Net;

// CharacterClass(서버 Common::ECharacterClass)와 MaxMoveSpeed·MaxSkills 는 Shared/Schema/character.yml·combat.yml 에서 생성된다(Gen/).
// 행 ClassSpec(csv 열)과 ClassTable 읽기(형식·범위·id·skills 목록·겹침, skills 의 ref)는 Shared/Schema/game-data.yml 에서 생성된다(Gen/GameData.cs).

/// <summary>
/// 직업 한 줄(classes.csv). <c>GameData.Instance.Get&lt;ClassSpec&gt;(id)</c>. 기술은 skills.csv id 로 적고(skills 열 "1|2|3" → <c>SkillIds</c>),
/// <see cref="ClassTable.PostLoad"/>가 그 줄 수치(<see cref="Skills"/>, <b>서버 판정과 같은 값</b>)를 채운다.
/// </summary>
public readonly partial record struct ClassSpec
{
    /// <summary>이 직업이 쓰는 기술(1~4개, 키 1·2·3·4 순서, 첫 번째가 기본 공격). 다른 기술을 보내면 서버가 UnknownSkill 로 거절한다.</summary>
    public IReadOnlyList<SkillSpec> Skills { get; init; } = [];

    public SkillSpec BasicAttack => Skills[0];
}

/// <summary>
/// 저장소 <c>Shared/Data/classes.csv</c>. <b>서버(ZoneServer <c>ClassTable</c>)와 같은 파일, 같은 검사</b>를 한다 -- 표와 코드(<see cref="CharacterClass"/>)가
/// 어긋나면(코드에 없는 id, id 와 다른 key, 빠진 직업) 서버처럼 뜨지 않는다. Godot 을 모르는 코드라 StressBot 도 같이 쓴다.
/// <list type="bullet">
/// <item>OnLoaded(Load 끝): key 가 코드의 직업 이름과 맞나, 코드의 직업이 다 있나</item>
/// <item><see cref="PostLoad"/>: 기술 수치 채우기(첫 기술은 self 금지)</item>
/// <item><see cref="CheckModels"/>: 모델 파일이 있나(클라이언트만)</item>
/// </list>
/// </summary>
public sealed partial class ClassTable
{
    // 서버 Common::kClassKeys 와 같은 목록. 직업을 늘릴 때 같이 고칠 곳(Shared/Schema/character.yml·서버 코드·csv·DB CHECK·여기)은 Src/Server/Common/Src/CharacterClass.h 맨 위.
    private static readonly Dictionary<CharacterClass, string> Keys = new()
    {
        [CharacterClass.Knight] = "knight",
        [CharacterClass.Mage] = "mage",
    };

    private partial void OnLoaded(CsvTable table)
    {
        for (var index = 0; index < rows_.Count; index++)
        {
            var row = rows_[index];
            if (!Keys.TryGetValue(row.Id, out var expectedKey))
            {
                throw new InvalidDataException($"{Where(index, "id")} 코드에 없는 직업 id {(int)row.Id}");
            }

            if (row.Key != expectedKey)
            {
                throw new InvalidDataException($"{Where(index, "key")} id {(int)row.Id} 의 key 는 '{expectedKey}' 여야 한다: '{row.Key}'");
            }
        }

        foreach (var (id, key) in Keys.Where(pair => !byKey_.ContainsKey((uint)pair.Key)))
        {
            throw new InvalidDataException($"{table.Name} 직업 '{key}'(id {(int)id}) 줄이 없다");
        }
    }

    /// <summary>표 사이: 기술 id 의 수치를 채운다(skills.csv 에 있나는 GameData 의 ref 검사가 먼저 본다). 첫 칸(기본 공격)은 self 금지.</summary>
    public void PostLoad(SkillTable skills)
    {
        for (var index = 0; index < rows_.Count; index++)
        {
            var row = rows_[index];
            var list = new List<SkillSpec>();
            foreach (var skillId in row.SkillIds)
            {
                list.Add(skills.Find(skillId) is { } skill
                    ? skill
                    : throw new InvalidDataException($"{Where(index, "skills")} skills.csv 에 없는 기술 {skillId}"));

                // 첫 칸은 기본 공격(대상에게 쓰는 기술)이다. 자기 효과를 두면 기본 공격이 없어진다(서버와 같은 검사, 리뷰 C1-05).
                if (list.Count == 1 && list[0].IsSelf)
                {
                    throw new InvalidDataException($"{Where(index, "skills")} 첫 기술(기본 공격)은 자기 효과(self)일 수 없다: {skillId}");
                }
            }

            Replace(index, row with { Skills = list });
        }
    }

    /// <summary>표 밖과 맞춰 보기(클라이언트만, <c>GameData.Verify</c>): 모델 파일이 있나.</summary>
    public void CheckModels(Func<string, bool> modelExists)
    {
        for (var index = 0; index < rows_.Count; index++)
        {
            var spec = rows_[index];
            if (!modelExists(spec.Model))
            {
                throw new InvalidDataException($"{Where(index, "model")} 모델 '{spec.Model}' 이 없다(Src/Client/Assets/Models/{spec.Model}.glb)");
            }
        }
    }
}
