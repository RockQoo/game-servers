namespace GameClient.Net;

// MonsterLook(monsters.csv 의 클라이언트 열 id·name·model·height·ai)과 MonsterTable(읽기)은 Shared/Schema/game-data.yml 에서 생성된다(Gen/GameData.cs).
// 서버는 같은 파일에서 수치를, 클라이언트는 이름·모델·키를 쓰고, 출현 통지의 variant(= id 열) 하나로 둘이 맞물린다.

public readonly partial record struct MonsterLook
{
    /// <summary>표에 없는 id -- 서버가 csv 보다 새 종류를 보낸 경우. 번호를 이름으로, 빈 모델(분홍 상자)로.</summary>
    public static MonsterLook Unknown(byte id) => new(id, $"몬스터 #{id}", string.Empty, 1.5f, MonsterAi.Melee);
}

public sealed partial class MonsterTable
{
    /// <summary>표 밖과 맞춰 보기(클라이언트만, <c>GameData.Verify</c>): 모델 파일(<c>Src/Client/Assets/Models/&lt;model&gt;.glb</c>)이 있나.</summary>
    /// <param name="modelExists">모델 이름이 실제 파일로 있는지.</param>
    public void CheckModels(Func<string, bool> modelExists)
    {
        for (var index = 0; index < rows_.Count; index++)
        {
            var look = rows_[index];
            if (!modelExists(look.Model))
            {
                throw new InvalidDataException($"{Where(index, "model")} 모델 '{look.Model}' 이 없다(Src/Client/Assets/Models/{look.Model}.glb)");
            }
        }
    }
}
