using GameClient.Ui;
using Godot;

namespace GameClient.Sandbox;

/// <summary>죽지 않는 허수아비: HP 가 바닥나면 다시 찬다. 밀려나면 잠시 뒤 제자리로 걸어 돌아간다.</summary>
public sealed partial class SandboxDummy : Node3D
{
    public const float Radius = 0.5f;
    private const Int32 MaxHp = 300;
    private const double KnockbackSeconds = 0.22;
    private const double ReturnAfter = 1.5;
    private const float ReturnSpeed = 1.6f;
    private const Int32 BarCells = 20;

    private readonly SandboxActor _actor;
    private readonly Label3D _bar;
    private readonly Vector3 _home;
    private Int32 _hp = MaxHp;
    private Vector3 _knockFrom;
    private Vector3 _knockTo;
    private double _knockT = -1;
    private double _sinceHit = 10;
    // 피격·넉백 클립이 끝날 때까지
    private double _busyFor;

    public SandboxDummy(SandboxActor actor, Vector3 home)
    {
        _actor = actor;
        _home = home;
        Position = home;
        AddChild(_actor);
        _bar = UiKit.Nameplate(string.Empty, new Vector3(0, actor.Height + 0.35f, 0), new Color("#e0473c"), size: 40);
        AddChild(_bar);
        var name = UiKit.Nameplate("허수아비 (죽지 않음)", new Vector3(0, actor.Height + 0.7f, 0), Colors.White, size: 36);
        AddChild(name);
        UpdateBar();
        _actor.Play("idle");
    }

    public Int32 TotalDamage { get; private set; }

    public void FaceTowards(Vector3 point) => _actor.Facing = SandboxActor.FacingOf(point - Position);

    public void ApplyHit(SandboxHit hit)
    {
        TotalDamage += hit.Damage;
        _hp -= hit.Damage;
        if (_hp <= 0)
        {
            _hp = MaxHp;
            _actor.FloatText("리셋", UiKit.Muted, size: 40);
        }

        UpdateBar();
        _actor.Flash();
        _actor.FloatText(hit.Damage.ToString(), hit.Knockback != 0 ? UiKit.Accent : Colors.White,
            size: hit.Knockback != 0 ? 80 : 64);
        FaceTowards(hit.From);
        _sinceHit = 0;

        // 음수 넉백 = 끌어당기기(From 쪽으로).
        if (hit.Knockback != 0)
        {
            var away = Position - hit.From;
            away.Y = 0;
            _knockFrom = Position;
            _knockTo =
                Position + (away.LengthSquared() > 0.0001f ? away.Normalized() : Vector3.Forward) * hit.Knockback;
            _knockT = 0;
            // 끌려올 때는 넘어지지 않는다
            var isBig = hit.Knockback >= 2.5f;
            var clip = isBig ? "knockback" : "hit";
            _actor.Play(clip, blend: 0.05, shouldRestart: true);
            _busyFor = _actor.ClipLength(clip);
        }
        else
        {
            _actor.Play("hit", blend: 0.05, shouldRestart: true);
            _busyFor = _actor.ClipLength("hit");
        }
    }

    public override void _Process(double delta)
    {
        _sinceHit += delta;
        _busyFor -= delta;

        if (_knockT >= 0)
        {
            _knockT += delta / KnockbackSeconds;
            var t = (float)Math.Min(_knockT, 1.0);
            // 처음에 세게, 끝에 느리게
            Position = _knockFrom.Lerp(_knockTo, 1f - ((1f - t) * (1f - t)));
            if (_knockT >= 1)
            {
                _knockT = -1;
            }

            return;
        }

        var toHome = _home - Position;
        toHome.Y = 0;
        var isWalking = _sinceHit > ReturnAfter && toHome.Length() > 0.05f;
        if (isWalking)
        {
            var step = Math.Min(toHome.Length(), ReturnSpeed * (float)delta);
            Position += toHome.Normalized() * step;
            _actor.TurnTowards(toHome, (float)delta, 8f);
        }

        if (_busyFor <= 0)
        {
            _actor.Play(isWalking ? "walk" : "idle", blend: 0.2);
        }
    }

    private void UpdateBar()
    {
        var filled = (Int32)Math.Ceiling((double)_hp * BarCells / MaxHp);
        _bar.Text = $"{new string('■', filled)}{new string('□', BarCells - filled)}  {_hp}/{MaxHp}";
    }
}
