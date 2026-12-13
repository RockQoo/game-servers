using GameClient.Ui;
using Godot;

namespace GameClient.Game;

/// <summary>목표 위치로 보간해 따라간다. 다른 사람은 서버 통지마다, 내 캐릭터는 입력이 바로 목표가 된다.</summary>
public partial class CharacterView : Node3D
{
    private const string Idle = "idle";
    private const string Walk = "walk";
    private const string Attack = "attack";
    private const string Hit = "hit";
    private const string Die = "die";

    // 픽셀. BarPixelSize 를 곱한 것이 월드 크기다.
    private const int BarWidth = 100;
    private const int BarHeight = 10;
    private const float BarPixelSize = 0.009f;

    private static ImageTexture? s_white;

    private readonly Node3D body_;
    private readonly Node3D model_;
    private readonly Label3D name_;
    private readonly AnimationPlayer? animator_;
    private readonly Sprite3D barFill_;
    private readonly Node3D barAnchor_;
    private readonly MeshInstance3D ring_;
    private float markerScale_ = 1f;
    private readonly float height_;
    private Vector3 target_;
    private ulong lastMoveAtMs_;
    private float followTime_ = MinFollowTime;   // 위치가 오는 간격에 맞춘다(MoveTo)
    private float facing_;
    private float walkPhase_;
    private float fade_ = 1f;
    private bool dead_;
    private string? oneShot_;   // 공격·피격처럼 한 번 틀고 돌아오는 것. 끝나기 전엔 걷기/쉬기로 덮지 않는다
    private HitFlash? _flash;
    private Vector3 _knockFrom;
    private float _knockLeft;
    private float _knockSeconds = KnockSeconds;
    private const float KnockSeconds = 0.18f;
    private const float RollSeconds = 0.4f;
    private const float RollAnimSpeed = 1.3f;
    private const string Roll = "roll";

    public CharacterView(Node3D model, float height, string name, Color nameColor, bool mine, Color? ringColor = null)
    {
        height_ = height;
        body_ = new Node3D();
        model_ = model;
        body_.AddChild(model_);
        AddChild(body_);

        animator_ = ModelLibrary.FindAnimator(model_);
        if (animator_ is not null)
        {
            // glb 에는 반복 여부가 없다.
            foreach (var loop in new[] { Idle, Walk })
            {
                if (animator_.HasAnimation(loop))
                {
                    animator_.GetAnimation(loop).LoopMode = Animation.LoopModeEnum.Linear;
                }
            }

            animator_.AnimationFinished += OnAnimationFinished;
            Play(Idle);
        }

        name_ = UiKit.Nameplate(name, new Vector3(0, height + 0.6f, 0), nameColor);
        AddChild(name_);

        (barAnchor_, barFill_) = AddBar(new Vector3(0, height + 0.2f, 0), mine ? UiKit.Accent : new Color("#e0473c"));

        ring_ = new MeshInstance3D
        {
            Mesh = new TorusMesh { InnerRadius = 0.5f, OuterRadius = 0.62f, Rings = 32 },
            MaterialOverride = new StandardMaterial3D
            {
                AlbedoColor = mine ? UiKit.Accent : ringColor is { } ring ? ring with { A = 0.85f } : new Color(1, 1, 1, 0.55f),
                ShadingMode = BaseMaterial3D.ShadingModeEnum.Unshaded,
                Transparency = BaseMaterial3D.TransparencyEnum.Alpha,
            },
            Position = new Vector3(0, 0.03f, 0),
            Scale = new Vector3(1, 0.15f, 1),
        };
        AddChild(ring_);
    }

    public string DisplayName
    {
        set => name_.Text = value;
    }

    /// <summary>F3 시야 보기에서 카메라가 멀어질 때 표식만 키운다. 모델 크기는 그대로다(나무와 비율 유지).</summary>
    public void SetMarkerScale(float scale)
    {
        if (Mathf.IsEqualApprox(scale, markerScale_))
        {
            return;
        }

        markerScale_ = scale;
        ring_.Scale = new Vector3(scale, 0.15f, scale);
        barAnchor_.Scale = Vector3.One * scale;
        name_.Scale = Vector3.One * scale;
        name_.Position = new Vector3(0, height_ + 0.2f + (0.4f * scale), 0);
    }

    public void Place(Vector3 position)
    {
        _knockLeft = 0f;
        Position = target_ = position;
    }

    /// <summary>NPC 는 HP 가 없어 머리 위 막대를 숨긴다.</summary>
    public void HideHpBar() => barAnchor_.Visible = false;

    public Vector3 Target => target_;

    // 위치가 오는 간격이 짧으면(Near 50ms) 이 최소값, 길면(Far 200ms) 그 간격으로 늘려 다음 위치가 올 때까지 끊기지 않고 미끄러지게 한다.
    private const float MinFollowTime = 0.1f;
    private const float MaxFollowTime = 0.3f;

    public void MoveTo(Vector3 target)
    {
        var now = Time.GetTicksMsec();
        if (target != target_ && lastMoveAtMs_ != 0)
        {
            var interval = (now - lastMoveAtMs_) / 1000f;
            followTime_ = Mathf.Clamp(interval, MinFollowTime, MaxFollowTime);
        }

        if (target != target_)
        {
            lastMoveAtMs_ = now;
        }

        target_ = target;
    }

    // 밀림·끌림: 걷는 보간 대신 짧게 감속하며 미끄러진다. 바라보는 방향은 그대로(맞은 쪽을 본 채 밀려난다).
    public void KnockTo(Vector3 to) => SlideTo(to, KnockSeconds);

    // 회피: 구르기는 굴러가는 동작과 함께 미끄러지고, 점멸은 바로 옮기며 번쩍인다.
    public void Dodge(Vector3 to, bool blink)
    {
        if (blink)
        {
            Place(to);
            _flash ??= AddFlash();
            _flash.Flash(1f, 0.2);
            return;
        }

        facing_ = FacingOf(to - Position);
        body_.Rotation = new Vector3(0, facing_, 0);
        SlideTo(to, RollSeconds);
        if (!dead_ && animator_ is not null && animator_.HasAnimation(Roll))
        {
            oneShot_ = Roll;
            animator_.Stop();
            animator_.Play(Roll, customSpeed: RollAnimSpeed);
        }
    }

    private void SlideTo(Vector3 to, float seconds)
    {
        _knockFrom = Position;
        _knockSeconds = seconds;
        _knockLeft = seconds;
        target_ = to;
        lastMoveAtMs_ = Time.GetTicksMsec();
    }

    public void FaceTowards(Vector3 point)
    {
        var toPoint = point - Position;
        if (toPoint.LengthSquared() > 0.0001f)
        {
            facing_ = FacingOf(toPoint);
        }
    }

    // 모델은 얼굴이 +X 쪽이다(ModelLibrary.Create 가 돌려 둔다). +Z 기준으로 셈하면 90도 어긋나 옆을 보고 걷는다.
    // -Z 인 이유: Y 회전 θ 는 +X 를 (cos θ, 0, -sin θ) 로 보낸다.
    private static float FacingOf(Vector3 direction) => Mathf.Atan2(-direction.Z, direction.X);

    /// <summary>0이 되면 쓰러지고, 다시 차면(부활) 일어난다.</summary>
    public void SetHp(int hp, int maxHp)
    {
        var ratio = maxHp > 0 ? Mathf.Clamp((float)hp / maxHp, 0f, 1f) : 0f;
        var fill = Mathf.RoundToInt(BarWidth * ratio);
        barFill_.Visible = fill > 0;
        barFill_.RegionRect = new Rect2(0, 0, Math.Max(fill, 1), BarHeight);

        var dead = hp <= 0;
        if (dead == dead_)
        {
            return;
        }

        dead_ = dead;
        oneShot_ = null;
        Play(dead ? Die : Idle);
    }

    public void PlayAttack() => PlayOnce(Attack);

    /// <summary>예측으로 튼 공격 동작을 서버가 거절했을 때 끊는다(다른 한 번 동작은 그대로).</summary>
    public void CancelAttack()
    {
        if (oneShot_ != Attack || animator_ is null)
        {
            return;
        }

        oneShot_ = null;
        animator_.Stop();
        Play(Idle);
    }

    /// <summary>쓰러지는 것은 <see cref="SetHp"/>가 튼다.</summary>
    public void PlayHit(int damage, bool mine)
    {
        ShowDamage(damage, mine);
        PlayOnce(Hit);
        if (damage > 0)
        {
            _flash ??= AddFlash();
            _flash.Flash();
        }
    }

    // 맞는 일이 없는 NPC 가 덧씌우기 재질을 갖지 않게 처음 맞을 때 단다.
    private HitFlash AddFlash()
    {
        var flash = new HitFlash(model_);
        AddChild(flash);
        return flash;
    }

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
        if (_knockLeft > 0f)
        {
            _knockLeft = Mathf.Max(0f, _knockLeft - dt);
            var t = 1f - (_knockLeft / _knockSeconds);
            Position = _knockFrom.Lerp(target_, 1f - Mathf.Pow(1f - t, 3f));
            return;
        }

        var toTarget = target_ - Position;
        var moving = toTarget.LengthSquared() > 0.0004f;
        if (moving)
        {
            facing_ = FacingOf(toTarget);
            // 아주 멀면(순간 이동 등) 미끄러지지 않고 바로 옮긴다.
            Position = toTarget.LengthSquared() > 100f ? target_ : Position.Lerp(target_, Mathf.Clamp(dt / followTime_, 0f, 1f));
            walkPhase_ += dt * 12f;
        }
        else
        {
            walkPhase_ = 0;
        }

        body_.Rotation = new Vector3(0, Mathf.LerpAngle(body_.Rotation.Y, facing_, Mathf.Clamp(dt * 14f, 0, 1)), 0);

        if (animator_ is null)
        {
            // 애니메이션을 굽지 않은 모델은 통통 튀는 것으로 걷기를 대신한다.
            model_.Position = new Vector3(0, moving ? Mathf.Abs(Mathf.Sin(walkPhase_)) * 0.12f : 0f, 0);
            model_.Rotation = new Vector3(moving ? Mathf.Sin(walkPhase_) * 0.08f : 0f, 0, 0);
        }
        else if (!dead_ && oneShot_ is null)
        {
            Play(moving ? Walk : Idle);
        }
    }

    private void PlayOnce(string animation)
    {
        if (dead_ || animator_ is null || !animator_.HasAnimation(animation))
        {
            return;
        }

        oneShot_ = animation;
        animator_.Stop();   // 같은 것을 연달아 틀어도 처음부터
        animator_.Play(animation);
    }

    private void Play(string animation)
    {
        if (animator_ is not null && animator_.HasAnimation(animation) && animator_.CurrentAnimation != animation)
        {
            animator_.Play(animation, customBlend: 0.15);
        }
    }

    private void OnAnimationFinished(StringName animation)
    {
        if (oneShot_ is not null && animation == oneShot_)
        {
            oneShot_ = null;
        }
    }

    // 채움은 크기 대신 그림 영역 폭으로 줄인다: 왼쪽 끝이 고정되고, 빌보드라 회전해도 어긋나지 않는다.
    private (Node3D Anchor, Sprite3D Fill) AddBar(Vector3 position, Color fillColor)
    {
        var anchor = new Node3D { Position = position };
        AddChild(anchor);
        anchor.AddChild(BarSprite(new Color(0, 0, 0, 0.6f), BarWidth + 4, BarHeight + 4, priority: 1));
        var fill = BarSprite(fillColor, BarWidth, BarHeight, priority: 2);
        anchor.AddChild(fill);
        return (anchor, fill);
    }

    private static Sprite3D BarSprite(Color color, int width, int height, int priority) => new()
    {
        Texture = White(),
        RegionEnabled = true,
        RegionRect = new Rect2(0, 0, width, height),
        Centered = false,
        Offset = new Vector2(-width / 2f, -height / 2f),
        PixelSize = BarPixelSize,
        Modulate = color,
        Billboard = BaseMaterial3D.BillboardModeEnum.Enabled,
        NoDepthTest = true,
        Shaded = false,
        RenderPriority = priority,
    };

    private static ImageTexture White()
    {
        if (s_white is null)
        {
            var image = Image.CreateEmpty(BarWidth + 4, BarHeight + 4, false, Image.Format.Rgba8);
            image.Fill(Colors.White);
            s_white = ImageTexture.CreateFromImage(image);
        }

        return s_white;
    }

    // 피해 숫자와 겹치지 않게 더 높이서 더 천천히 떠오른다.
    public void ShowGain(string text, Color color) =>
        FloatText(text, color, size: 52, x: (float)GD.RandRange(-0.2, 0.2), fromY: height_ + 0.8f, toY: height_ + 1.7f, seconds: 1.1);

    private void ShowDamage(int damage, bool mine) =>
        FloatText(damage.ToString(), mine ? new Color("#ff5a4e") : Colors.White, size: 64,
            x: (float)GD.RandRange(-0.3, 0.3), fromY: height_ + 0.4f, toY: height_ + 1.2f, seconds: 0.8);

    private void FloatText(string text, Color color, int size, float x, float fromY, float toY, double seconds)
    {
        var label = UiKit.Nameplate(text, new Vector3(x, fromY, 0), color, size: size);
        label.RenderPriority = 3;
        AddChild(label);
        var tween = label.CreateTween().SetParallel();
        tween.TweenProperty(label, "position:y", toY, seconds).SetEase(Tween.EaseType.Out).SetTrans(Tween.TransitionType.Cubic);
        tween.TweenProperty(label, "modulate:a", 0f, seconds).SetEase(Tween.EaseType.In);
        tween.Chain().TweenCallback(Callable.From(label.QueueFree));
    }
}
