using GameClient.Net;
using Godot;

namespace GameClient.Game.Fx;

/// <summary>
/// 서버 기술 통지에 맞춘 연출(skills.csv fx 열). 판정은 서버가 했다: 여기는 보이기만 한다.
/// 위치는 화면 좌표(m)로 받고, 기술 크기(서버 단위)는 scale 을 곱해 m 로 쓴다. 터지는 모습은 샌드박스와 같은 <see cref="SpellLooks"/>.
/// </summary>
public sealed partial class SkillFx : Node3D
{
    // 연쇄 번개: 앞 줄기에서 이만큼 안에 온 다음 타격은 앞 대상에서 이어 그린다(서버는 한 번 튈 때마다 100ms)
    private const double ChainLinkSeconds = 0.4;
    // 연쇄 번개 첫 타격 시각에서 이만큼 지나도 맞은 통지가 없으면 빗나간 번개
    private const double ChainMissSlack = 0.25;
    // 연쇄 기록을 지우는 나이: 이어 그리기(ChainLinkSeconds)와 빗나감 판단(첫 타격 + ChainMissSlack)이 끝난 뒤
    private const double ChainForgetSeconds = 1.0;
    // 레이(즉시 맞는 화살)는 이 속도로 빠르게 날아가는 화살로 보인다(m/s)
    private const float RaySpeed = 45f;
    private const double MinFlightSeconds = 0.05;
    private static readonly Color s_defaultTint = new(1f, 0.6f, 0.2f);

    private readonly ModelLibrary _models;
    private readonly float _scale;
    // 시각이 되면 틀 연출(시전자마다, 취소되면 버린다)
    private readonly List<Scheduled> _schedules = [];
    // 운석처럼 시전 동안 보이는 것(취소되면 지운다)
    private readonly Dictionary<Int64, Node3D> _castBodies = [];
    private readonly Dictionary<Int64, (Vector3 At, double Time)> _chainLasts = [];
    private double _now;

    /// <param name="scale">서버 좌표 1 = scale 미터(<c>WorldScreen</c>와 같은 값).</param>
    public SkillFx(ModelLibrary models, float scale)
    {
        _models = models;
        _scale = scale;
    }

    public static Color TintOf(SkillSpec spec) =>
        spec.Tint.Length > 0 && Color.HtmlIsValid(spec.Tint) ? Color.FromHtml(spec.Tint) : s_defaultTint;

    /// <summary>직선 투사체(Launch): from 에서 to 로 seconds 동안 곧게. fx 가 투사체가 아니면 false(부른 쪽이 기본 구를 그린다).</summary>
    public bool TryLaunch(SkillSpec spec, Vector3 from, Vector3 to, double seconds)
    {
        var flat = to - from;
        flat.Y = 0;
        if (ProjectileLook.Find(spec.Fx) is not { } look || flat.LengthSquared() <= 0f)
        {
            return false;
        }

        var distance = flat.Length();
        Fly(look, spec, from, flat / distance, distance, distance / (float)Math.Max(seconds, MinFlightSeconds));
        return true;
    }

    /// <summary>레이(즉시 맞는 직선): 화살이 아주 빠르게 날아간다.</summary>
    public void Ray(SkillSpec spec, Vector3 from, Vector3 to)
    {
        var flat = to - from;
        flat.Y = 0;
        if (ProjectileLook.Find(spec.Fx) is { } look && flat.LengthSquared() > 0f)
        {
            var distance = flat.Length();
            Fly(look, spec, from, flat / distance, distance, RaySpeed);
        }
    }

    private void Fly(ProjectileLook look, SkillSpec spec, Vector3 from, Vector3 direction, float distance,
        float speed)
    {
        var body = look.Model is { } model ? _models.CreateProp(model) : SpellVfx.Orb(TintOf(spec),
            SpellLooks.BoltOrbRadius);
        AddChild(new FlyingProjectile(body, look.Axis, direction, speed, distance, look.IsSpinning, null)
        {
            Position = from + new Vector3(0, SpellLooks.HandHeight, 0),
        });
    }

    /// <summary>
    /// 동작 시작(Swing, 시전 없는 기술): 첫 타격 시각(seconds 뒤)에 범위가 터진다.
    /// 운석은 시전 시작(<see cref="CastStart"/>)에서 이미 맡았다.
    /// </summary>
    public void Swing(Int64 caster, SkillSpec spec, Vector3 casterAt, Vector3 aimAt, double seconds)
    {
        var aim = AreaAim.Of(spec, casterAt, aimAt, _scale);
        var tint = TintOf(spec);
        switch (spec.Fx)
        {
            case "fireball":
                SpellLooks.Fireball(this, SpellLooks.Hand(casterAt, aim.Direction), aim.Center, seconds, tint);
                Schedule(caster, seconds, () => SpellLooks.Burst(this, aim.Center, aim.Size, tint, false, false));
                break;
            case "pull":
                Schedule(caster, seconds, () => SpellLooks.Burst(this, aim.Center, aim.Size, tint, true, false));
                break;
            case "ice_spear":
                Schedule(caster, seconds,
                    () => SpellLooks.IceSpear(this, casterAt, aim.Direction, aim.Size, aim.Width, tint));
                break;
            case "frost_breath":
                Schedule(caster, seconds,
                    () => SpellLooks.FrostBreath(this, casterAt, aim.Direction, aim.Size, spec.AngleDeg, tint));
                break;
            case "chain_lightning":
                ExpectChain(caster, casterAt, aim.Direction, seconds, tint);
                break;
        }
    }

    /// <summary>시전 시작: 운석은 시전 + 첫 타격까지(seconds) 하늘에서 떨어져 그때 터진다.</summary>
    public void CastStart(Int64 caster, SkillSpec spec, Vector3 casterAt, Vector3 aimAt, double seconds)
    {
        if (spec.Fx != "meteor")
        {
            return;
        }

        var aim = AreaAim.Of(spec, casterAt, aimAt, _scale);
        var tint = TintOf(spec);
        Cancel(caster);
        _castBodies[caster] = SpellLooks.Meteor(this, aim.Center, seconds, tint);
        Schedule(caster, seconds, () =>
        {
            _castBodies.Remove(caster);
            SpellLooks.Burst(this, aim.Center, aim.Size, tint, false, true);
        });
    }

    /// <summary>시전 취소(CastCancel): 아직 틀지 않은 연출과 떨어지는 운석을 지운다.</summary>
    public void Cancel(Int64 caster)
    {
        _schedules.RemoveAll(item => item.Caster == caster);
        if (_castBodies.Remove(caster, out var body) && IsInstanceValid(body))
        {
            body.QueueFree();
        }
    }

    /// <summary>시전자가 사라짐: 연쇄 기록만 지운다.</summary>
    /// <remarks>예약 연출은 남긴다 -- 시야 밖으로 걸어 나가도 서버는 남은 타격을 계속하고, 멈출 때(쓰러짐·존 이동)는 CastCancel 이 따로 온다.</remarks>
    public void ForgetChain(Int64 caster) => _chainLasts.Remove(caster);

    /// <summary>연쇄 번개 한 타격(서버 결과): 앞 대상(또는 손)에서 이번 대상 가슴으로.</summary>
    public void ChainHit(Int64 caster, SkillSpec spec, Vector3 hand, Vector3 target)
    {
        var to = target + new Vector3(0, SpellLooks.ChestHeight, 0);
        var from = _chainLasts.TryGetValue(caster, out var last) && _now - last.Time <= ChainLinkSeconds
            ? last.At : hand;
        SpellVfx.Lightning(this, from, to, TintOf(spec), 0);
        _chainLasts[caster] = (to, _now);
    }

    /// <summary>점멸: 사라지는 자리와 나타나는 자리.</summary>
    public void Blink(SkillSpec spec, Vector3 from, Vector3 to)
    {
        SpellLooks.BlinkPuff(this, from, TintOf(spec));
        SpellLooks.BlinkPuff(this, to, TintOf(spec));
    }

    private void ExpectChain(Int64 caster, Vector3 casterAt, Vector3 direction, double seconds, Color tint)
    {
        var swungAt = _now;
        Schedule(caster, seconds + ChainMissSlack, () =>
        {
            var isHit = _chainLasts.TryGetValue(caster, out var last) && last.Time >= swungAt;
            if (!isHit)
            {
                SpellLooks.MissLightning(this, SpellLooks.Hand(casterAt, direction), direction, tint);
            }
        });
    }

    private void Schedule(Int64 caster, double seconds, Action action) =>
        _schedules.Add(new Scheduled(caster, _now + seconds, action));

    public override void _Process(double delta)
    {
        _now += delta;
        for (var i = 0; i < _schedules.Count; i++)
        {
            if (_schedules[i].At <= _now)
            {
                var due = _schedules[i];
                _schedules.RemoveAt(i--);
                due.Action();
            }
        }

        ForgetOldChains();
    }

    private void ForgetOldChains()
    {
        if (_chainLasts.Count == 0)
        {
            return;
        }

        foreach (var (caster, last) in _chainLasts)
        {
            if (_now - last.Time > ChainForgetSeconds)
            {
                _chainLasts.Remove(caster);
            }
        }
    }

    private sealed record Scheduled(Int64 Caster, double At, Action Action);
}
