using GameClient.Net;

namespace GameClient.Game;

/// <summary>다른 유닛 머리 위 표시 옵션(왼쪽 상태 창에서 고른다).</summary>
public partial class WorldScreen
{
    public NameplateSettings Nameplates => _nameplates;

    public void SetNameplateMode(UnitKind kind, NameplateMode mode)
    {
        _nameplates.Set(kind, mode);
        foreach (var other in _others.Values)
        {
            other.RefreshNameplate();
        }
    }
}
