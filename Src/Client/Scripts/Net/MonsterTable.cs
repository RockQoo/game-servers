namespace GameClient.Net;

// MonsterLook·MonsterTable 은 Shared/Schema/game-data.yml 에서 생성된다(Gen/GameData.cs).
// 서버는 같은 파일에서 수치를, 클라이언트는 이름·모델·키를 쓰고, 출현 통지의 variant(= id 열) 하나로 둘이 맞물린다.

public readonly partial record struct MonsterLook
{
    private const float UnknownHeight = 1.5f;

    /// <summary>서버가 csv 보다 새 종류를 보낸 경우. 빈 모델은 분홍 상자로 보인다.</summary>
    public static MonsterLook Unknown(Byte id) => new(id, $"몬스터 #{id}", string.Empty, UnknownHeight, MonsterAi.Melee);
}

public sealed partial class MonsterTable
{
    /// <summary>클라이언트만(<c>GameData.Verify</c>).</summary>
    public void CheckModels(Func<string, bool> modelExists)
    {
        for (var index = 0; index < _rows.Count; index++)
        {
            var look = _rows[index];
            if (!modelExists(look.Model))
            {
                throw new InvalidDataException(
                    $"{Where(index, "model")} 모델 '{look.Model}' 이 없다(Src/Client/Assets/Models/{look.Model}.glb)");
            }
        }
    }
}
