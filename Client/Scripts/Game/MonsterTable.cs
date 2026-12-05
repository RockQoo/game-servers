using GameClient.Net;

namespace GameClient.Game;

/// <summary>몬스터 한 종류의 화면 정보(monsters.csv 의 클라이언트 열). <c>GameData.Instance.Get&lt;MonsterLook&gt;(id)</c>.</summary>
public readonly record struct MonsterLook(byte Id, string Name, string Model, float Height) : IDataRow
{
    public uint Key => Id;

    /// <summary>표에 없는 id -- 서버가 csv 보다 새 종류를 보낸 경우. 번호를 이름으로, 빈 모델(분홍 상자)로.</summary>
    public static MonsterLook Unknown(byte id) => new(id, $"몬스터 #{id}", string.Empty, 1.5f);
}

/// <summary>
/// 저장소 <c>Data/monsters.csv</c>. <b>서버(ZoneServer <c>MonsterTable</c>)와 같은 파일</b>을 읽는다 -- 서버는 수치를, 클라이언트는
/// 이름·모델·키를 쓰고, 출현 통지의 variant(= id 열) 하나로 둘이 맞물린다. 몬스터를 늘리면 이 파일에 한 줄 더하면 된다.
/// <list type="bullet">
/// <item><see cref="Load"/>: 줄마다 형식·범위, id 겹침</item>
/// <item><see cref="PostLoad"/>: 표 밖과 맞춰 보기 -- 모델 파일(<c>Client/Assets/Models/&lt;model&gt;.glb</c>)이 있나</item>
/// </list>
/// 틀리면 <see cref="InvalidDataException"/>(<see cref="GameData.Load"/>가 뜨기 전에 멈춘다).
/// </summary>
public sealed class MonsterTable
{
    private readonly Dictionary<uint, MonsterLook> looks_ = [];
    private readonly Dictionary<uint, string> where_ = [];

    /// <summary>id → 줄. <c>GameData</c>가 <c>Get&lt;MonsterLook&gt;</c>으로 내준다.</summary>
    public IReadOnlyDictionary<uint, MonsterLook> Rows => looks_;

    public static MonsterTable Load(CsvTable table)
    {
        var result = new MonsterTable();
        foreach (var row in table.Rows)
        {
            var id = (byte)row.Int("id", 1, 255);
            if (result.looks_.ContainsKey(id))
            {
                throw new InvalidDataException($"{row.Where("id")} id {id} 가 겹친다");
            }

            result.looks_[id] = new MonsterLook(id, row.Text("name"), row.Text("model"), row.Float("height", 0.1f, 20f));
            result.where_[id] = row.Where("model");
        }

        return result;
    }

    /// <param name="modelExists">모델 이름이 실제 파일로 있는지.</param>
    public void PostLoad(Func<string, bool> modelExists)
    {
        foreach (var look in looks_.Values.Where(look => !modelExists(look.Model)))
        {
            throw new InvalidDataException($"{where_[look.Id]} 모델 '{look.Model}' 이 없다(Client/Assets/Models/{look.Model}.glb)");
        }
    }
}
