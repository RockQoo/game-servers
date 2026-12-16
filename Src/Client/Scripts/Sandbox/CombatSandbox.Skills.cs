using GameClient.Ui;
using Godot;

namespace GameClient.Sandbox;

public sealed partial class CombatSandbox
{
    // ---- 기술 ----

    private bool CanAct() =>
        _aimSlot < 0 && _channelLeft < 0 && (_rollT < 0 || _rollT >= RollCancelAt)
            && (_skill is not { } skill || _skillT >= skill.CancelableAt);

    /// <summary>input: 퀵슬롯 번호 또는 <see cref="Basic"/>(우클릭).</summary>
    private void Use(Int32 input)
    {
        if (input == Basic && (_aimSlot >= 0 || (_channelLeft >= 0 && _skill is null)))
        {
            // 조준·모으기 중 우클릭은 취소
            CancelSpell();
            return;
        }

        if (input != Basic && (input < 0 || input >= _kit.Slots.Length || _now < _readyTimes[input]))
        {
            return;
        }

        if (!CanAct())
        {
            _buffered = input;
            _bufferedAt = _now;
            return;
        }

        SandboxSkill skill;
        if (input == Basic)
        {
            _chainStep = _chainStep >= 0 && _now <= _chainUntil ? (_chainStep + 1) % _kit.BasicSkills.Length : 0;
            skill = _kit.BasicSkills[_chainStep];
        }
        else
        {
            skill = _kit.Slots[input];
            _chainStep = -1;
            if (skill.IsAimed)
            {
                BeginAim(input, skill);
                return;
            }

            _readyTimes[input] = _now + skill.Cooldown;
        }

        _rollT = -1;
        _player.Facing = SandboxActor.FacingOf(Target() - _player.Position);
        StartSkill(skill, input == Basic ? -1 : input);
    }

    private void StartSkill(SandboxSkill skill, Int32 slot)
    {
        _skill = skill;
        _skillSlot = slot;
        _skillT = 0;
        _nextHit = 0;
        _player.Play(skill.Clip, skill.Speed, blend: ActionBlendSeconds, shouldRestart: true);
    }

    // ---- 마법: 누르고 있으면 조준(범위 표시) → 떼면 고정 → 모으기(Channel) → 시전 클립 → 판정 요청 → Delay 뒤 터짐 ----

    private void BeginAim(Int32 slot, SandboxSkill skill)
    {
        _rollT = -1;
        _aimSlot = slot;
        _aimT = 0;
        _demoReleaseAt = _now + DemoAimHoldSeconds;
        _aimIndicator = new SandboxIndicator(skill);
        _world.AddChild(_aimIndicator);
        _aimIndicator.Place(AimCast(skill));
        _player.Play("raise", blend: SpellArmBlendSeconds, shouldRestart: true);
    }

    private SandboxCast AimCast(SandboxSkill skill) =>
        SandboxCast.Aim(skill, _player.Position, _player.Forward, Target());

    private void UpdateAim(float dt)
    {
        var skill = _kit.Slots[_aimSlot];
        var cast = AimCast(skill);
        _aimIndicator?.Place(cast);
        _player.TurnTowards(cast.Direction, dt, AimTurnRate);
        _aimT += dt;
        if (_aimT >= _player.ClipLength("raise"))
        {
            // 마법사 idle 클립 = Spell idle(손을 든 채)
            _player.Play("idle", blend: SpellIdleBlendSeconds);
        }

        var isReleased = _isDemo ? _now >= _demoReleaseAt : !Input.IsKeyPressed(Key.Key1 + _aimSlot);
        if (isReleased)
        {
            ReleaseAim(skill, cast);
        }
    }

    // 쿨다운은 시전을 시작할 때 쓰고 취소돼도 돌려주지 않는다(서버 규칙과 같다).
    private void ReleaseAim(SandboxSkill skill, SandboxCast cast)
    {
        _readyTimes[_aimSlot] = _now + skill.Cooldown;
        _castSlot = _aimSlot;
        _aimSlot = -1;
        _cast = cast;
        _player.Facing = SandboxActor.FacingOf(cast.Direction);
        _castIndicator = _aimIndicator;
        _aimIndicator = null;
        _castIndicator?.Lock(skill.Channel + (skill.HitTimes[0] / skill.Speed) + skill.Delay, () => Impact(cast));
        if (skill.Channel > 0)
        {
            _channelLeft = skill.Channel;
            _player.Play("idle", blend: SpellIdleBlendSeconds);
            return;
        }

        StartSkill(skill, _castSlot);
    }

    private void UpdateChannel(float dt)
    {
        _channelLeft -= dt;
        if (MoveInput() != Vector3.Zero)
        {
            _player.FloatText("시전 취소", UiKit.Muted, size: SandboxActor.NoticeTextSize);
            CancelSpell();
            UpdateMove(dt);
            return;
        }

        if (_channelLeft <= 0)
        {
            _channelLeft = -1;
            StartSkill(_cast.Skill, _castSlot);
        }
    }

    /// <summary>판정을 요청하기 전(조준·모으기)만 취소된다. 요청한 마법은 그대로 터진다.</summary>
    private void CancelSpell()
    {
        _aimIndicator?.QueueFree();
        _aimIndicator = null;
        _castIndicator?.QueueFree();
        _castIndicator = null;
        _aimSlot = -1;
        _channelLeft = -1;
        if (_skill is { IsAimed: true })
        {
            _skill = null;
            _skillSlot = -1;
        }
    }

    private void CastStrike(SandboxCast cast)
    {
        var skill = cast.Skill;
        // 이제 서버가 판정한다: 끝까지 차오르고 터진다
        _castIndicator = null;
        if (skill.IsBlink)
        {
            Blink(cast.Center, skill.Tint);
            return;
        }

        _judge.RequestArea(_now, cast, Count);
        if (skill.Area == SandboxArea.Circle && skill.Delay > 0 && !skill.IsPulling)
        {
            var from = skill.IsFalling ? cast.Center + s_meteorFallOffset : Hand();
            SandboxVfx.Fly(_world, from, cast.Center + new Vector3(0, FlyLandHeight, 0), skill.Delay, skill.Tint,
                skill.IsFalling ? MeteorOrbRadius : FireballOrbRadius);
        }
    }

    // 화면의 터짐은 클라이언트 연출이다(맞았는지와 피해는 판정 결과가 오면 따로 보인다).
    private void Impact(SandboxCast cast)
    {
        var skill = cast.Skill;
        var facing = SandboxActor.FacingOf(cast.Direction);
        switch (skill.Area)
        {
            case SandboxArea.Circle when !skill.IsBlink:
                SandboxVfx.Burst(_world, cast.Center,
                    skill.IsPulling ? skill.AreaRadius * PullBurstRadiusRatio : skill.AreaRadius, skill.Tint,
                    skill.IsFalling ? MeteorBurstSeconds : BurstSeconds);
                break;
            case SandboxArea.Line:
                SandboxVfx.Spike(_world, cast.Origin, cast.Direction, skill.Range, skill.Tint);
                SandboxVfx.Flash(_world, SandboxVfx.Strip(skill.Range, skill.AreaWidth), cast.Origin, facing,
                    skill.Tint);
                break;
            case SandboxArea.Cone:
                SandboxVfx.Flash(_world, SandboxVfx.Sector(0, skill.Range, skill.ArcDegrees), cast.Origin, facing,
                    skill.Tint);
                break;
        }
    }

    // 점멸 기술과 마법사 회피가 같은 모습을 쓴다.
    private void Blink(Vector3 to, Color tint)
    {
        SandboxVfx.Burst(_world, _player.Position, BlinkBurstRadius, tint, BlinkBurstSeconds);
        _player.Position = to;
        KeepApartFromDummy();
        SandboxVfx.Burst(_world, _player.Position, BlinkBurstRadius, tint, BlinkBurstSeconds);
    }

    private Vector3 Hand() => _player.Position + (_player.Forward * HandForward) + new Vector3(0, HandHeight, 0);

    private Vector3 Target() => _isDemo ? _dummies[0].Position : AimPoint();

    private List<Vector3> Targets()
    {
        _targets.Clear();
        _targets.AddRange(_dummies.Select(dummy => dummy.Position));
        return _targets;
    }

    private SandboxDummy NearestDummy() =>
        _dummies.MinBy(dummy => (dummy.Position - _player.Position).LengthSquared())!;

    private void ChainStrike(SandboxSkill skill)
    {
        var orderedTargets =
            _judge.RequestChain(_now, skill, _player.Position, _player.Forward, Targets(), SandboxDummy.Radius);
        Count(orderedTargets.Count);
        var from = Hand();
        if (orderedTargets.Count == 0)
        {
            // 빗나감: 허공에 짧게
            SandboxVfx.Lightning(_world, from,
                from + (_player.Forward * MissLightningLength) + new Vector3(0, -MissLightningDrop, 0), skill.Tint, 0);
            return;
        }

        for (var i = 0; i < orderedTargets.Count; i++)
        {
            var to = _targets[orderedTargets[i]] + new Vector3(0, ChestHeight, 0);
            SandboxVfx.Lightning(_world, from, to, skill.Tint, i * skill.ChainStep);
            from = to;
        }
    }

    private void EndSkill()
    {
        if (_skill is not null && _skillSlot < 0)
        {
            // 우클릭이 끝나거나 끊긴 뒤 이만큼 안에 다시 누르면 다음 단계
            _chainUntil = _now + SandboxSkill.ChainGrace;
        }

        _skill = null;
        _skillSlot = -1;
    }

    private void UpdateSkill(SandboxSkill skill, float dt)
    {
        var before = _skillT;
        _skillT += dt * skill.Speed;

        if (skill.Lunge > 0 && skill.LungeTo > skill.LungeFrom)
        {
            var from = Math.Clamp(before, skill.LungeFrom, skill.LungeTo);
            var to = Math.Clamp(_skillT, skill.LungeFrom, skill.LungeTo);
            var step = skill.Lunge * (float)((to - from) / (skill.LungeTo - skill.LungeFrom));
            // 가장 가까운 허수아비
            var isTouching = DistanceToDummy() <= PlayerRadius + SandboxDummy.Radius + ContactGap && IsFacingDummy();
            if (step > 0 && !isTouching)
            {
                _player.Position += _player.Forward * step;
            }

            if (isTouching && skill.HasContactHit && _nextHit == 0 && _skillT <= skill.LungeTo)
            {
                Strike(skill);
            }
        }

        while (_nextHit < skill.HitTimes.Length && _skillT >= skill.HitTimes[_nextHit])
        {
            Strike(skill);
        }

        if (_skillT >= _player.ClipLength(skill.Clip))
        {
            EndSkill();
            if (skill.IsAimed || skill.IsChain || skill.Projectile == SandboxKit.Bolt)
            {
                _player.Play("lower", blend: SpellArmBlendSeconds, shouldRestart: true);
                _settleUntil = _now + _player.ClipLength("lower");
            }
        }
        else if (_skillT >= skill.CancelableAt && MoveInput() != Vector3.Zero)
        {
            // 뒤 동작은 이동으로 끊는다
            EndSkill();
            UpdateMove(dt);
        }
    }

    // 타격 하나(근접이면 판정 요청, 투사체면 던지기). _nextHit 를 하나 넘긴다.
    private void Strike(SandboxSkill skill)
    {
        var isLastHit = _nextHit == skill.HitTimes.Length - 1;
        _nextHit++;
        if (skill.IsAimed)
        {
            CastStrike(_cast);
            return;
        }

        if (skill.IsChain)
        {
            ChainStrike(skill);
            return;
        }

        if (skill.Projectile is { } model)
        {
            Throw(skill, model);
            return;
        }

        Count(_judge.Request(_now, skill, isLastHit, _player.Position, _player.Forward, Targets(),
            SandboxDummy.Radius));
    }

    private void Throw(SandboxSkill skill, string model)
    {
        for (var i = 0; i < skill.Count; i++)
        {
            var angle = skill.Count > 1
                ? Mathf.DegToRad(skill.SpreadDegrees * (((float)i / (skill.Count - 1)) - SpreadCenterRatio)) : 0f;
            var direction = _player.Forward.Rotated(Vector3.Up, angle);
            var from = _player.Position + (direction * ThrowStartForward);
            var (reach, hits) = _judge.RequestProjectile(_now, skill, from, direction, Targets(), SandboxDummy.Radius);
            Count(hits);

            var stopAt = reach is { } hit && !skill.IsPiercing ? hit : skill.Range;
            var body = model == SandboxKit.Bolt
                ? SandboxVfx.Orb(skill.Tint, BoltOrbRadius) : _main.Models.CreateProp(model);
            var projectile =
                new SandboxProjectile(body, skill.IsLongAxisX, direction, skill.ProjectileSpeed, stopAt,
                skill.IsSpinning,
                reach is not null && !skill.IsPiercing ? Spark : null)
                {
                    Position = from + new Vector3(0, HandHeight, 0),
                };
            _world.AddChild(projectile);
        }
    }

    private void Count(Int32 hits)
    {
        if (hits > 0)
        {
            _hits += hits;
        }
        else
        {
            _misses++;
        }
    }

    // ---- 피격 연출(판정 결과가 온 뒤) ----

    private void ApplyHit(SandboxHit hit)
    {
        _applied++;
        var dummy = _dummies[hit.Target];
        dummy.ApplyHit(hit);
        _recentHits.Enqueue((_now, hit.Damage));
        Spark(dummy.Position + new Vector3(0, ChestHeight, 0)
            + ((hit.From - dummy.Position).Normalized() * SparkToward));

        var nowMs = Time.GetTicksMsec();
        if (_isHitStopOn && hit.HitStop > 0)
        {
            Engine.TimeScale = HitStopTimeScale;
            _hitStopEndMs = Math.Max(_hitStopEndMs, nowMs + (UInt64)(hit.HitStop * MsPerSecond));
        }

        if (_isShakeOn && hit.Shake > 0)
        {
            _shakeAmp = Math.Max(_shakeAmp, hit.Shake);
            _shakeEndMs = nowMs + (UInt64)(ShakeSeconds * MsPerSecond);
        }
    }

    // 히트스톱은 시간 배율을 낮춰 모두 멈칫하게 하므로, 끝나는 시각은 실제 시간으로 본다.
    private void EndHitStop()
    {
        if (Engine.TimeScale < 1 && Time.GetTicksMsec() >= _hitStopEndMs)
        {
            Engine.TimeScale = 1;
        }
    }

    private void Spark(Vector3 at)
    {
        for (var i = 0; i < SparksPerHit; i++)
        {
            var spark = new MeshInstance3D
            {
                Mesh = new SphereMesh
                {
                    Radius = SparkRadius,
                    Height = SparkHeight,
                    RadialSegments = SparkRadialSegments,
                    Rings = SparkRings,
                },
                MaterialOverride = s_sparkMaterial,
                Position = at,
            };
            AddChild(spark);
            var direction = new Vector3((float)GD.RandRange(-1, 1), (float)GD.RandRange(SparkMinUp, 1),
                (float)GD.RandRange(-1, 1)).Normalized();
            var tween = spark.CreateTween().SetParallel();
            tween.TweenProperty(spark, "position",
                    at + (direction * (float)GD.RandRange(SparkMinDistance, SparkMaxDistance)), SparkSeconds)
                .SetEase(Tween.EaseType.Out).SetTrans(Tween.TransitionType.Cubic);
            tween.TweenProperty(spark, "scale", Vector3.Zero, SparkSeconds).SetEase(Tween.EaseType.In);
            tween.Chain().TweenCallback(Callable.From(spark.QueueFree));
        }
    }

    // ---- 기타 ----

    private float DistanceToDummy()
    {
        var between = NearestDummy().Position - _player.Position;
        between.Y = 0;
        return between.Length();
    }

    private bool IsFacingDummy()
    {
        var toDummy = NearestDummy().Position - _player.Position;
        toDummy.Y = 0;
        return toDummy.LengthSquared() < MinLengthSquared
            || _player.Forward.AngleTo(toDummy.Normalized()) < Mathf.DegToRad(FacingDummyDegrees);
    }

    private void KeepApartFromDummy()
    {
        foreach (var dummy in _dummies)
        {
            var away = _player.Position - dummy.Position;
            away.Y = 0;
            var minimum = PlayerRadius + SandboxDummy.Radius;
            if (away.Length() < minimum)
            {
                _player.Position = dummy.Position
                    + ((away.LengthSquared() > MinLengthSquared ? away.Normalized() : Vector3.Back) * minimum);
            }
        }
    }

    private Vector3 AimPoint()
    {
        var mouse = GetViewport().GetMousePosition();
        var origin = _camera.ProjectRayOrigin(mouse);
        var direction = _camera.ProjectRayNormal(mouse);
        return Mathf.Abs(direction.Y) < FlatRayEpsilon ? _player.Position + _player.Forward
            : origin + (direction * (-origin.Y / direction.Y));
    }
}
