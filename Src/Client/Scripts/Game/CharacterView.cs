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
    private const Int32 BarWidth = 100;
    private const Int32 BarHeight = 10;
    private const float BarPixelSize = 0.009f;
    // 막대 뒤 검은 테두리를 위아래·좌우로 2픽셀씩 더 크게
    private const Int32 BarBorderPx = 4;
    private static readonly Color s_barBackground = new(0, 0, 0, 0.6f);

    // 머리 위 이름표·HP 막대가 모델 키보다 올라가는 높이. 표식이 커지면(F3) 이름표만 더 올린다.
    private const float NameplateLift = 0.6f;
    private const float BarLift = 0.2f;
    private const float NameplateLiftPerScale = 0.4f;

    // 발밑 고리: 납작하게 눌러 바닥 바로 위에 둔다.
    private const float RingInnerRadius = 0.5f;
    private const float RingOuterRadius = 0.62f;
    private const Int32 RingSegments = 32;
    private const float RingAlpha = 0.85f;
    private static readonly Color s_neutralRingColor = new(1, 1, 1, 0.55f);
    private const float RingY = 0.03f;
    private const float RingFlatten = 0.15f;

    private const float MsPerSecond = 1000f;
    private const double BlinkFlashSeconds = 0.2;
    private const float MinFacingLengthSquared = 0.0001f;
    // 쓰러져 투명해질수록 이 배율까지 작아진다
    private const float FadedBodyScale = 0.85f;
    private const float KnockEaseExponent = 3f;
    private const float MovingLengthSquared = 0.0004f;
    private const float SnapLengthSquared = 100f;
    private const float WalkPhasePerSecond = 12f;
    private const float TurnRate = 14f;
    private const float BobHeight = 0.12f;
    private const float BobTilt = 0.08f;
    private const double AnimationBlendSeconds = 0.15;

    // 떠오르는 글자(얻은 것·피해 숫자). 막대보다 위에 그린다.
    private const Int32 FloatTextPriority = 3;
    private const Int32 GainFontSize = 52;
    private const double GainSpreadX = 0.2;
    private const float GainFromY = 0.8f;
    private const float GainToY = 1.7f;
    private const double GainSeconds = 1.1;
    private const Int32 DamageFontSize = 64;
    private const double DamageSpreadX = 0.3;
    private const float DamageFromY = 0.4f;
    private const float DamageToY = 1.2f;
    private const double DamageSeconds = 0.8;

    private static ImageTexture? s_white;

    private readonly Node3D _body;
    private readonly Node3D _model;
    private readonly Label3D _name;
    private readonly AnimationPlayer? _animator;
    private readonly Sprite3D _barFill;
    private readonly Node3D _barAnchor;
    private readonly MeshInstance3D _ring;
    private float _markerScale = 1f;
    private readonly float _height;
    private Vector3 _target;
    private UInt64 _lastMoveAtMs;
    // 위치가 오는 간격에 맞춘다(MoveTo)
    private float _followTime = MinFollowTime;
    private float _facing;
    private float _walkPhase;
    private float _fade = 1f;
    private bool _isDead;
    // 공격·피격처럼 한 번 틀고 돌아오는 것. 끝나기 전엔 걷기/쉬기로 덮지 않는다
    private string? _oneShot;
    private HitFlash? _flash;
    private Vector3 _knockFrom;
    private float _knockLeft;
    private float _knockSeconds = KnockSeconds;
    private const float KnockSeconds = 0.18f;
    private const float RollSeconds = 0.4f;
    private const float RollAnimSpeed = 1.3f;
    private const string Roll = "roll";

    public CharacterView(Node3D model, float height, string name, Color nameColor, bool isMine, Color? ringColor = null)
    {
        _height = height;
        _body = new Node3D();
        _model = model;
        _body.AddChild(_model);
        AddChild(_body);

        _animator = ModelLibrary.FindAnimator(_model);
        if (_animator is not null)
        {
            // glb 에는 반복 여부가 없다.
            foreach (var loop in new[] { Idle, Walk, Run })
            {
                if (_animator.HasAnimation(loop))
                {
                    _animator.GetAnimation(loop).LoopMode = Animation.LoopModeEnum.Linear;
                }
            }

            _animator.AnimationFinished += OnAnimationFinished;
            Play(Idle);
        }

        _name = UiKit.Nameplate(name, new Vector3(0, height + NameplateLift, 0), nameColor);
        AddChild(_name);

        (_barAnchor, _barFill) = AddBar(new Vector3(0, height + BarLift, 0),
            isMine ? UiKit.Accent : new Color("#e0473c"));

        _ring = new MeshInstance3D
        {
            Mesh = new TorusMesh { InnerRadius = RingInnerRadius, OuterRadius = RingOuterRadius, Rings = RingSegments },
            MaterialOverride = new StandardMaterial3D
            {
                AlbedoColor =
                    isMine ? UiKit.Accent : ringColor is { } ring ? ring with { A = RingAlpha } : s_neutralRingColor,
                ShadingMode = BaseMaterial3D.ShadingModeEnum.Unshaded,
                Transparency = BaseMaterial3D.TransparencyEnum.Alpha,
            },
            Position = new Vector3(0, RingY, 0),
            Scale = new Vector3(1, RingFlatten, 1),
        };
        AddChild(_ring);
    }

    public string DisplayName
    {
        set => _name.Text = value;
    }

    /// <summary>F3 시야 보기에서 카메라가 멀어질 때 표식만 키운다. 모델 크기는 그대로다(나무와 비율 유지).</summary>
    public void SetMarkerScale(float scale)
    {
        if (Mathf.IsEqualApprox(scale, _markerScale))
        {
            return;
        }

        _markerScale = scale;
        _ring.Scale = new Vector3(scale, RingFlatten, scale);
        _barAnchor.Scale = Vector3.One * scale;
        _name.Scale = Vector3.One * scale;
        _name.Position = new Vector3(0, _height + BarLift + (NameplateLiftPerScale * scale), 0);
    }

    public void Place(Vector3 position)
    {
        _knockLeft = 0f;
        CancelPendingDash();
        Position = _target = position;
        ForgetLastPosition();
    }

    /// <summary>NPC 는 HP 가 없어 머리 위 막대를 숨긴다.</summary>
    public void HideHpBar() => _barAnchor.Visible = false;

    /// <summary>머리 위 이름표와 HP 막대를 따로 켜고 끈다(머리 위 표시 옵션).</summary>
    public void ShowOverhead(bool isNameShown, bool isBarShown)
    {
        _name.Visible = isNameShown;
        _barAnchor.Visible = isBarShown;
    }

    public Vector3 Target => _target;

    // 위치가 오는 간격이 짧으면(Near 50ms) 이 최소값, 길면(Far 200ms) 그 간격으로 늘려 다음 위치가 올 때까지 끊기지 않고 미끄러지게 한다.
    private const float MinFollowTime = 0.1f;
    private const float MaxFollowTime = 0.3f;

    public void MoveTo(Vector3 target)
    {
        // 쓰러진 뒤 늦게 닿은 이동으로 누운 몸이 미끄러지지 않게(일어날 때는 Place 로 옮긴다).
        // 돌진을 기다리는 동안도: 서버는 이미 도착 자리라 걸어가면 돌진이 먼저 끝나 보인다.
        if (_isDead || _dashWait >= 0)
        {
            return;
        }

        var now = Time.GetTicksMsec();
        if (target != _target && _lastMoveAtMs != 0)
        {
            var interval = (now - _lastMoveAtMs) / MsPerSecond;
            _followTime = Mathf.Clamp(interval, MinFollowTime, MaxFollowTime);
        }

        if (target != _target)
        {
            _lastMoveAtMs = now;
        }

        _target = target;
    }

    // 밀림·끌림: 걷는 보간 대신 짧게 감속하며 미끄러진다. 바라보는 방향은 그대로(맞은 쪽을 본 채 밀려난다).
    public void KnockTo(Vector3 to)
    {
        CancelPendingDash();
        SlideTo(to, KnockSeconds);
    }

    // 회피: 구르기는 굴러가는 동작과 함께 미끄러지고, 점멸은 바로 옮기며 번쩍인다.
    public void Dodge(Vector3 to, bool isBlink)
    {
        CancelPendingDash();
        if (isBlink)
        {
            Place(to);
            _flash ??= AddFlash();
            _flash.Flash(1f, BlinkFlashSeconds);
            return;
        }

        _facing = FacingOf(to - Position);
        _body.Rotation = new Vector3(0, _facing, 0);
        SlideTo(to, RollSeconds);
        if (!_isDead && _animator is not null && _animator.HasAnimation(Roll))
        {
            _oneShot = Roll;
            _animator.SpeedScale = 1f;
            _animator.Stop();
            _animator.Play(Roll, customSpeed: RollAnimSpeed);
        }
    }

    private void SlideTo(Vector3 to, float seconds)
    {
        _knockFrom = Position;
        _knockSeconds = seconds;
        _knockLeft = seconds;
        _target = to;
        _lastMoveAtMs = Time.GetTicksMsec();
    }

    public void FaceTowards(Vector3 point)
    {
        if (_isDead)
        {
            return;
        }

        var toPoint = point - Position;
        if (toPoint.LengthSquared() > MinFacingLengthSquared)
        {
            _facing = FacingOf(toPoint);
        }
    }

    /// <summary>지금 보는 방향(월드 x·y, 길이 1). 화면 Y 회전 θ 는 월드 (cos θ, sin θ) 다(FacingOf 의 거꾸로).</summary>
    public (float X, float Y) FacingDirection => (MathF.Cos(_facing), MathF.Sin(_facing));

    // 모델은 얼굴이 +X 쪽이다(ModelLibrary.Create 가 돌려 둔다). +Z 기준으로 셈하면 90도 어긋나 옆을 보고 걷는다.
    // -Z 인 이유: Y 회전 θ 는 +X 를 (cos θ, 0, -sin θ) 로 보낸다.
    private static float FacingOf(Vector3 direction) => Mathf.Atan2(-direction.Z, direction.X);

    /// <summary>0이 되면 쓰러지고, 다시 차면(부활) 일어난다.</summary>
    public void SetHp(Int32 hp, Int32 maxHp)
    {
        ShowHpBar(hp, maxHp);
        var isDead = hp <= 0;
        var isFirst = !_hasHp;
        _hasHp = true;
        if (isDead == _isDead)
        {
            return;
        }

        _isDead = isDead;
        _oneShot = null;
        FinishPendingDashIfDead();
        if (isDead && isFirst)
        {
            ShowDeadPose();
            return;
        }

        if (_animator is not null)
        {
            _animator.SpeedScale = 1f;
        }

        Play(isDead ? Die : Idle);
    }

    private void ShowHpBar(Int32 hp, Int32 maxHp)
    {
        var ratio = maxHp > 0 ? Mathf.Clamp((float)hp / maxHp, 0f, 1f) : 0f;
        var fill = Mathf.RoundToInt(BarWidth * ratio);
        _barFill.Visible = fill > 0;
        _barFill.RegionRect = new Rect2(0, 0, Math.Max(fill, 1), BarHeight);
    }

    /// <summary>예측으로 튼 공격 동작을 서버가 거절했을 때 끊는다(다른 한 번 동작은 그대로).</summary>
    public void CancelAttack()
    {
        if (_oneShot is null || _oneShot != _attackClip || _animator is null)
        {
            return;
        }

        _oneShot = null;
        _animator.Stop();
        Play(Idle);
    }

    /// <summary>쓰러지는 것은 <see cref="SetHp"/>가 튼다.</summary>
    public void PlayHit(Int32 damage, bool isMine)
    {
        ShowDamage(damage, isMine);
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
        var flash = new HitFlash(_model);
        AddChild(flash);
        return flash;
    }

    public void SetFade(float alpha)
    {
        if (Mathf.IsEqualApprox(alpha, _fade))
        {
            return;
        }

        _fade = alpha;
        _name.Modulate = _name.Modulate with { A = alpha };
        _body.Scale = Vector3.One * Mathf.Lerp(FadedBodyScale, 1f, alpha);
    }

    public override void _Process(double delta)
    {
        var dt = (float)delta;
        TickPendingDash(dt);
        if (_knockLeft > 0f)
        {
            _knockLeft = Mathf.Max(0f, _knockLeft - dt);
            var t = 1f - (_knockLeft / _knockSeconds);
            Position = _knockFrom.Lerp(_target, 1f - Mathf.Pow(1f - t, KnockEaseExponent));
            ForgetLastPosition();
            return;
        }

        var toTarget = _target - Position;
        var isMoving = toTarget.LengthSquared() > MovingLengthSquared;
        if (isMoving)
        {
            _facing = FacingOf(toTarget);
            // 아주 멀면(순간 이동 등) 미끄러지지 않고 바로 옮긴다.
            Position = toTarget.LengthSquared() > SnapLengthSquared ? _target
                : Position.Lerp(_target, Mathf.Clamp(dt / _followTime, 0f, 1f));
            _walkPhase += dt * WalkPhasePerSecond;
        }
        else
        {
            _walkPhase = 0;
        }

        MeasureSpeed(dt);
        _body.Rotation = new Vector3(0,
            Mathf.LerpAngle(_body.Rotation.Y, _facing, Mathf.Clamp(dt * TurnRate, 0, 1)), 0);

        if (_animator is null)
        {
            // 애니메이션을 굽지 않은 모델은 통통 튀는 것으로 걷기를 대신한다.
            _model.Position = new Vector3(0, isMoving ? Mathf.Abs(Mathf.Sin(_walkPhase)) * BobHeight : 0f, 0);
            _model.Rotation = new Vector3(isMoving ? Mathf.Sin(_walkPhase) * BobTilt : 0f, 0, 0);
        }
        else if (!_isDead && _oneShot is null)
        {
            PlayLocomotion();
        }
    }

    private void PlayOnce(string animation)
    {
        if (_isDead || _animator is null || !_animator.HasAnimation(animation))
        {
            return;
        }

        _oneShot = animation;
        _animator.SpeedScale = 1f;
        // 같은 것을 연달아 틀어도 처음부터
        _animator.Stop();
        _animator.Play(animation);
    }

    private void Play(string animation)
    {
        if (_animator is not null && _animator.HasAnimation(animation) && _animator.CurrentAnimation != animation)
        {
            _animator.Play(animation, customBlend: AnimationBlendSeconds);
        }
    }

    private void OnAnimationFinished(StringName animation)
    {
        if (_oneShot is not null && animation == _oneShot)
        {
            _oneShot = null;
        }
    }

    // 채움은 크기 대신 그림 영역 폭으로 줄인다: 왼쪽 끝이 고정되고, 빌보드라 회전해도 어긋나지 않는다.
    private (Node3D Anchor, Sprite3D Fill) AddBar(Vector3 position, Color fillColor)
    {
        var anchor = new Node3D { Position = position };
        AddChild(anchor);
        anchor.AddChild(BarSprite(s_barBackground, BarWidth + BarBorderPx, BarHeight + BarBorderPx, priority: 1));
        var fill = BarSprite(fillColor, BarWidth, BarHeight, priority: 2);
        anchor.AddChild(fill);
        return (anchor, fill);
    }

    private static Sprite3D BarSprite(Color color, Int32 width, Int32 height, Int32 priority) => new()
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
            var image = Image.CreateEmpty(BarWidth + BarBorderPx, BarHeight + BarBorderPx, false, Image.Format.Rgba8);
            image.Fill(Colors.White);
            s_white = ImageTexture.CreateFromImage(image);
        }

        return s_white;
    }

    // 피해 숫자와 겹치지 않게 더 높이서 더 천천히 떠오른다.
    public void ShowGain(string text, Color color) =>
        FloatText(text, color, size: GainFontSize, x: (float)GD.RandRange(-GainSpreadX, GainSpreadX),
            fromY: _height + GainFromY, toY: _height + GainToY, seconds: GainSeconds);

    private void ShowDamage(Int32 damage, bool isMine) =>
        FloatText(damage.ToString(), isMine ? new Color("#ff5a4e") : Colors.White, size: DamageFontSize,
            x: (float)GD.RandRange(-DamageSpreadX, DamageSpreadX), fromY: _height + DamageFromY,
            toY: _height + DamageToY, seconds: DamageSeconds);

    private void FloatText(string text, Color color, Int32 size, float x, float fromY, float toY, double seconds)
    {
        var label = UiKit.Nameplate(text, new Vector3(x, fromY, 0), color, size: size);
        label.RenderPriority = FloatTextPriority;
        AddChild(label);
        var tween = label.CreateTween().SetParallel();
        tween.TweenProperty(label, "position:y", toY, seconds).SetEase(Tween.EaseType.Out)
            .SetTrans(Tween.TransitionType.Cubic);
        tween.TweenProperty(label, "modulate:a", 0f, seconds).SetEase(Tween.EaseType.In);
        tween.Chain().TweenCallback(Callable.From(label.QueueFree));
    }
}
