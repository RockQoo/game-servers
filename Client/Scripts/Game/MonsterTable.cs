using GameClient.Net;

namespace GameClient.Game;

/// <summary>몬스터 한 종류의 화면 정보(monsters.csv 의 클라이언트 열).</summary>
public readonly record struct MonsterLook(byte Id, string Name, string Model, float Height);

/// <summary>
/// 저장소 <c>Data/monsters.csv</c>. <b>서버(ZoneServer <c>MonsterTable</c>)와 같은 파일</b>을 읽는다 -- 서버는 수치를, 클라이언트는
/// 이름·모델·키를 쓰고, 출현 통지의 variant(= id 열) 하나로 둘이 맞물린다. 몬스터를 늘리면 이 파일에 한 줄 더하면 된다.
/// 틀린 줄(숫자가 아님, 범위 밖, id 겹침, 없는 모델)은 던진다 -- <see cref="GameData.Preload"/>가 뜨기 전에 멈춘다.
/// </summary>
public sealed class MonsterTable
{
    private readonly Dictionary<byte, MonsterLook> looks_ = [];

    public int Count => looks_.Count;

    /// <param name="modelExists">모델 이름이 실제 파일로 있는지(<c>Client/Assets/Models/&lt;model&gt;.glb</c>).</param>
    public static MonsterTable Load(string path, Func<string, bool> modelExists)
    {
        var table = new MonsterTable();
        foreach (var row in CsvTable.Load(path).Rows)
        {
            var id = (byte)row.Int("id", 1, 255);
            var model = row.Text("model");
            if (table.looks_.ContainsKey(id))
            {
                throw new InvalidDataException($"{row.Where("id")} id {id} 가 겹친다");
            }

            if (!modelExists(model))
            {
                throw new InvalidDataException($"{row.Where("model")} 모델 '{model}' 이 없다(Client/Assets/Models/{model}.glb)");
            }

            table.looks_[id] = new MonsterLook(id, row.Text("name"), model, row.Float("height", 0.1f, 20f));
        }

        return table;
    }

    /// <summary>모르는 id 는 번호를 이름으로, 빈 모델(분홍 상자)로 돌려준다 -- 서버가 csv 보다 새 종류를 보낸 경우.</summary>
    public MonsterLook Find(byte id) =>
        looks_.TryGetValue(id, out var look) ? look : new MonsterLook(id, $"몬스터 #{id}", string.Empty, 1.5f);
}
