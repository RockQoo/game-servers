using GameClient.Net;
using Godot;

namespace GameClient.Game.Fx;

/// <summary>투사체 연출 이름(skills.csv fx) → 날리는 모델. Model 이 null 이면 빛나는 구(마법 화살).</summary>
public readonly record struct ProjectileLook(string? Model, LongAxis Axis, bool IsSpinning)
{
    private static readonly Dictionary<string, ProjectileLook> s_looks = new()
    {
        ["knife"] = new("proj_knife", LongAxis.Y, false),
        ["axe"] = new("proj_hand_axe", LongAxis.Y, true),
        ["spear"] = new("proj_spear", LongAxis.X, false),
        ["arrow"] = new("proj_arrow", LongAxis.Z, false),
        ["bolt"] = new(null, LongAxis.Y, false),
    };

    public static ProjectileLook? Find(string fx) => s_looks.TryGetValue(fx, out var look) ? look : null;
}

/// <summary>기술 범위의 화면 모양(m): 원 중심, 보는 방향, 크기(원·부채꼴 반지름, 직선 길이), 직선 폭.</summary>
public readonly record struct AreaAim(Vector3 Center, Vector3 Direction, float Size, float Width)
{
    private const float MinLengthSquared = 0.0001f;

    /// <param name="casterAt">서버가 고정한 시전 자리(화면 좌표).</param>
    /// <param name="aimAt">서버가 고정한 조준점(원+target 이면 원 중심).</param>
    public static AreaAim Of(SkillSpec spec, Vector3 casterAt, Vector3 aimAt, float scale)
    {
        var toAim = aimAt - casterAt;
        toAim.Y = 0;
        var direction = toAim.LengthSquared() > MinLengthSquared ? toAim.Normalized() : Vector3.Right;
        var center = spec.Shape == SkillShape.Circle && spec.IsOriginTarget ? aimAt : casterAt;
        return new AreaAim(center, direction, spec.Size * scale, spec.Width * scale);
    }
}
