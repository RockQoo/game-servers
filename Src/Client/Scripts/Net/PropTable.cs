namespace GameClient.Net;

// 행 PropPlacement 와 PropTable 읽기는 Shared/Schema/game-data.yml 에서 생성된다(Gen/GameData.cs). 여기는 훅만.

public sealed partial class PropTable
{
    /// <summary>x·y 는 존 왼쪽 아래 기준이라 한 변 밖이면 옆 존 바닥에 선다.</summary>
    public void PostLoad(ZoneTable zones)
    {
        for (var index = 0; index < _rows.Count; index++)
        {
            var prop = _rows[index];
            if (prop.X > zones.ZoneSize || prop.Y > zones.ZoneSize)
            {
                throw new InvalidDataException(
                    $"{Where(index, "x")} 자리 ({prop.X},{prop.Y}) 가 존 한 변 {zones.ZoneSize} 밖이다");
            }
        }
    }

    public void CheckModels(Func<string, bool> modelExists)
    {
        for (var index = 0; index < _rows.Count; index++)
        {
            var prop = _rows[index];
            if (!modelExists(prop.Model))
            {
                throw new InvalidDataException(
                    $"{Where(index, "model")} 모델 '{prop.Model}' 이 없다(Src/Client/Assets/Models/{prop.Model}.glb)");
            }
        }
    }
}
