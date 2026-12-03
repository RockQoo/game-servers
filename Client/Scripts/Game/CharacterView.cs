using GameClient.Ui;
using Godot;

namespace GameClient.Game;

/// <summary>
/// 캐릭터 하나의 3D 모습. 목표 위치로 부드럽게 따라가며(보간) 걷는 동안 통통 튄다.
/// 다른 플레이어는 서버 통지가 올 때마다 목표가 바뀌고, 내 캐릭터는 입력이 바로 목표가 된다.
/// </summary>
public partial class CharacterView : Node3D
{
    private readonly Node3D body_;
    private readonly Node3D model_;
    private readonly Label3D name_;
    private Vector3 target_;
    private float facing_;
    private float walkPhase_;
    private float fade_ = 1f;

    public CharacterView(Node3D model, float height, string name, Color nameColor, bool mine)
    {
        body_ = new Node3D();
        model_ = model;
        body_.AddChild(model_);
        AddChild(body_);

        name_ = UiKit.Nameplate(name, new Vector3(0, height + 0.4f, 0), nameColor);
        AddChild(name_);

        // 발밑 원: 내 캐릭터는 노란색, 다른 사람은 흰색. 위에서 볼 때 누가 누구인지 바로 보인다.
        AddChild(new MeshInstance3D
        {
            Mesh = new TorusMesh { InnerRadius = 0.5f, OuterRadius = 0.62f, Rings = 32 },
            MaterialOverride = new StandardMaterial3D
            {
                AlbedoColor = mine ? UiKit.Accent : new Color(1, 1, 1, 0.55f),
                ShadingMode = BaseMaterial3D.ShadingModeEnum.Unshaded,
                Transparency = BaseMaterial3D.TransparencyEnum.Alpha,
            },
            Position = new Vector3(0, 0.03f, 0),
            Scale = new Vector3(1, 0.15f, 1),
        });
    }

    public string DisplayName
    {
        set => name_.Text = value;
    }

    /// <summary>처음 나타날 때나 순간 이동할 때. 보간 없이 그 자리에 둔다.</summary>
    public void Place(Vector3 position) => Position = target_ = position;

    public void MoveTo(Vector3 target) => target_ = target;

    /// <summary>오래 소식이 없는 사람을 흐리게 그린다(0~1).</summary>
    public void SetFade(float alpha)
    {
        if (Mathf.IsEqualApprox(alpha, fade_))
        {
            return;
        }

        fade_ = alpha;
        name_.Modulate = name_.Modulate with { A = alpha };
        body_.Scale = Vector3.One * Mathf.Lerp(0.85f, 1f, alpha);
    }

    public override void _Process(double delta)
    {
        var dt = (float)delta;
        var toTarget = target_ - Position;
        var moving = toTarget.LengthSquared() > 0.0004f;
        if (moving)
        {
            facing_ = Mathf.Atan2(toTarget.X, toTarget.Z);
            // 목표가 아주 멀면(존을 건너뛴 순간 이동 등) 미끄러지지 않고 바로 옮긴다.
            Position = toTarget.LengthSquared() > 100f ? target_ : Position.Lerp(target_, Mathf.Clamp(dt / 0.1f, 0f, 1f));
            walkPhase_ += dt * 12f;
        }
        else
        {
            walkPhase_ = 0;
        }

        body_.Rotation = new Vector3(0, Mathf.LerpAngle(body_.Rotation.Y, facing_, Mathf.Clamp(dt * 14f, 0, 1)), 0);
        model_.Position = new Vector3(0, moving ? Mathf.Abs(Mathf.Sin(walkPhase_)) * 0.12f : 0f, 0);
        model_.Rotation = new Vector3(moving ? Mathf.Sin(walkPhase_) * 0.08f : 0f, 0, 0);
    }
}
