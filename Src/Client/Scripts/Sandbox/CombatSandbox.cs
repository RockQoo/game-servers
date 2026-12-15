using GameClient.Game;
using GameClient.Ui;
using Godot;

namespace GameClient.Sandbox;

/// <summary>
/// 서버 없이 전투 손맛을 맞추는 화면(<c>-- --sandbox</c>). 판정은 <see cref="SandboxJudge"/>(가짜 서버) 한 곳이고,
/// 여기는 입력 즉시 내 동작을 틀고 판정 결과가 오면 피격 연출만 한다 -- 서버에 붙일 때 판정 자리만 바꾸려고.
/// 거리 단위는 m(게임 화면은 서버 좌표 1 = 0.25m).
/// </summary>
public sealed partial class CombatSandbox : Node
{
    private const float CharacterHeight = 1.7f;
    private const float PlayerRadius = 0.4f;
    private const float WalkSpeed = 2.4f;
    private const float RunSpeed = 5.5f;
    private const double DoubleTapWindow = 0.25;
    private const float RollDistance = 4.5f;
    private const float RollAnimSpeed = 1.3f;
    // 구르기 길이의 이 비율까지 미끄러지고 나머지는 일어서기
    private const double RollMoveUntil = 0.75;
    // 이 비율부터 기술·이동으로 끊는다
    private const double RollCancelAt = 0.8;
    // 회피 점멸 뒤 굳는 시간(구르기 1.1초보다 짧다)
    private const double DodgeBlinkSeconds = 0.3;
    // 끊을 수 없을 때 누른 입력을 이만큼 기억했다가 쓴다
    private const double BufferWindow = 0.35;
    // 돌진이 이만큼 가까워지면 닿은 것
    private const float ContactGap = 0.35f;
    // 투사체가 나가는 높이
    private const float HandHeight = 1.2f;
    private const float HitStopTimeScale = 0.05f;
    private const double ShakeSeconds = 0.15;
    // 앞 동작을 끊을 수 있게 된 뒤 다음까지
    private const double DemoGap = 0.6;
    // 입력 기억의 우클릭
    private const Int32 Basic = -2;
    private const Int32 MaxSlots = 9;
    private static readonly double[] s_latencies = [0, 0.05, 0.1, 0.2];
    private static readonly StandardMaterial3D s_sparkMaterial = new()
    {
        AlbedoColor = new Color("#ffd27a"),
        ShadingMode = BaseMaterial3D.ShadingModeEnum.Unshaded,
    };

    private readonly Main _main;
    private readonly SandboxJudge _judge = new();
    private readonly double[] _readyTimes = new double[MaxSlots];
    private readonly double[] _remainingCooldowns = new double[MaxSlots];
    private readonly Dictionary<Key, double> _lastTapTimes = [];
    private readonly Queue<(double At, Int32 Damage)> _recentHits = new();
    private readonly bool _isDemo;

    private Node3D _world = null!;
    private SandboxActor _player = null!;
    private readonly List<SandboxDummy> _dummies = [];
    private readonly List<Vector3> _targets = [];
    private Camera3D _camera = null!;
    private MeshInstance3D _aimMarker = null!;
    private SandboxHud _hud = null!;
    private double _now;
    private SandboxKit _kit;
    private float _zoom = 1f;

    private SandboxSkill? _skill;
    // 퀵슬롯이면 번호, 우클릭이면 -1
    private Int32 _skillSlot = -1;
    // 클립 초
    private double _skillT;
    private Int32 _nextHit;
    // 마지막으로 쓴 우클릭 단계
    private Int32 _chainStep = -1;
    // 이때까지 다시 누르면 다음 단계
    private double _chainUntil;
    // 0~1
    private double _rollT = -1;
    private double _rollLength;
    private Vector3 _rollDir;
    private float _rollDistance;
    // 누르고 있는 마법(범위를 보이는 중)
    private Int32 _aimSlot = -1;
    private double _aimT;
    private SandboxIndicator? _aimIndicator;
    // 뗀 순간 고정한 조준(지금 마법)
    private SandboxCast _cast;
    private Int32 _castSlot = -1;
    private double _channelLeft = -1;
    // 판정 요청 전까지는 취소하면 지운다
    private SandboxIndicator? _castIndicator;
    // 마법을 마친 뒤 손 내리기(Spell lower)가 끝날 때
    private double _settleUntil;
    private double _demoReleaseAt;
    private Int32 _buffered = -1;
    private double _bufferedAt;

    private Int32 _latencyIndex;
    private bool _isHitStopOn = true;
    private bool _isShakeOn = true;
    private UInt64 _hitStopEndMs;
    private UInt64 _shakeEndMs;
    private float _shakeAmp;
    private Int32 _hits;
    private Int32 _misses;
    private Int32 _applied;
    private double _nextDemoAt = 1.0;
    private Int32 _demoStep;

    public CombatSandbox(Main main)
    {
        _main = main;
        _isDemo = main.Options.IsSandboxDemoEnabled;
        // --class=mage 로 마법사부터
        _kit = main.Options.Class == "mage" ? SandboxKit.Mage : SandboxKit.Knight;
    }

    public override void _Ready()
    {
        _world = new Node3D();
        AddChild(_world);
        Scenery.AddSkyAndSun(_world);
        _world.AddChild(new MeshInstance3D
        {
            Mesh = new PlaneMesh { Size = new Vector2(80, 80) },
            MaterialOverride = new StandardMaterial3D { AlbedoColor = new Color("#3d4a35"), Roughness = 1 },
        });
        // 움직임이 보이게 둘레에 소품을 흩어 둔다.
        foreach (var (model, x, z) in new[] { ("rock_medium", -6f, -4f), ("crate", 5f, -6f), ("barrel", 7f, 3f),
            ("rock_small", -4f, 6f), ("fence", 0f, -10f), ("bush", -9f, 1f) })
        {
            var prop = _main.Models.CreateProp(model);
            prop.Position = new Vector3(x, 0, z);
            _world.AddChild(prop);
        }

        SpawnPlayer(new Vector3(0, 0, 3), SandboxActor.FacingOf(Vector3.Forward));

        // 첫 허수아비(가운데)가 시연의 과녁이다. 나머지는 범위·연쇄가 여럿을 맞히는지 보려고 연쇄 거리(5m) 안에 둔다.
        foreach (var home in new[] { Vector3.Zero, new Vector3(-3f, 0, -1.5f), new Vector3(3f, 0, -2f),
            new Vector3(0.5f, 0, -4.5f) })
        {
            var dummy =
                new SandboxDummy(new SandboxActor(_main.Models.Create("kobold", 1.5f), 1.5f, ["idle", "walk"]), home);
            _world.AddChild(dummy);
            dummy.FaceTowards(_player.Position);
            _dummies.Add(dummy);
        }

        _aimMarker = new MeshInstance3D
        {
            Mesh = new TorusMesh { InnerRadius = 0.25f, OuterRadius = 0.32f, Rings = 24 },
            MaterialOverride = new StandardMaterial3D
            {
                AlbedoColor = new Color(1, 1, 1, 0.5f),
                ShadingMode = BaseMaterial3D.ShadingModeEnum.Unshaded,
                Transparency = BaseMaterial3D.TransparencyEnum.Alpha
            },
            Scale = new Vector3(1, 0.1f, 1),
        };
        _world.AddChild(_aimMarker);

        _camera = new Camera3D { Fov = 55 };
        _world.AddChild(_camera);
        UpdateCamera(1f);

        _hud = new SandboxHud(this, _main.Theme, _kit);
        _main.Summary = () => $"sandbox hits={_hits} misses={_misses} applied={_applied} " +
            $"damage={_dummies.Sum(dummy => dummy.TotalDamage)}";
    }

    public override void _ExitTree()
    {
        Engine.TimeScale = 1;
        _main.Summary = null;
    }

    public override void _Process(double delta)
    {
        var dt = (float)delta;
        _now += delta;
        EndHitStop();
        _judge.Deliver(_now, Targets(), SandboxDummy.Radius, ApplyHit);

        if (_isDemo)
        {
            RunDemo();
        }

        if (_rollT >= 0)
        {
            UpdateRoll(dt);
        }
        else if (_aimSlot >= 0)
        {
            UpdateAim(dt);
        }
        else if (_channelLeft >= 0)
        {
            UpdateChannel(dt);
        }
        else if (_skill is { } skill)
        {
            UpdateSkill(skill, dt);
        }
        else
        {
            UpdateMove(dt);
        }

        if (_buffered != -1)
        {
            if (_now - _bufferedAt > BufferWindow)
            {
                _buffered = -1;
            }
            else if (CanAct())
            {
                var input = _buffered;
                _buffered = -1;
                Use(input);
            }
        }

        KeepApartFromDummy();
        _aimMarker.Position = AimPoint() + new Vector3(0, 0.03f, 0);
        UpdateCamera(dt);
        UpdateHud();
    }

    public override void _UnhandledInput(InputEvent @event)
    {
        switch (@event)
        {
            case InputEventKey { Pressed: true, Echo: false } key:
                OnKey(key.Keycode);
                break;
            case InputEventMouseButton { Pressed: true, ButtonIndex: MouseButton.Right }:
                Use(Basic);
                break;
            case InputEventMouseButton { Pressed: true, ButtonIndex: MouseButton.WheelUp }:
                _zoom = Mathf.Clamp(_zoom - 0.1f, 0.5f, 2.5f);
                break;
            case InputEventMouseButton { Pressed: true, ButtonIndex: MouseButton.WheelDown }:
                _zoom = Mathf.Clamp(_zoom + 0.1f, 0.5f, 2.5f);
                break;
        }
    }

    private void OnKey(Key key)
    {
        if (key == Key.Tab)
        {
            SwitchKit();
            return;
        }

        if (key is >= Key.Key1 and <= Key.Key9)
        {
            Use((Int32)(key - Key.Key1));
            return;
        }

        switch (key)
        {
            case Key.W or Key.A or Key.S or Key.D:
                var last = _lastTapTimes.GetValueOrDefault(key, -10);
                _lastTapTimes[key] = _now;
                if (_now - last <= DoubleTapWindow)
                {
                    // 세 번째 누름이 또 구르기가 되지 않게
                    _lastTapTimes[key] = -10;
                    TryRoll(DirectionOf(key));
                }

                break;
            case Key.L:
                _latencyIndex = (_latencyIndex + 1) % s_latencies.Length;
                _judge.Latency = s_latencies[_latencyIndex];
                break;
            case Key.H:
                _isHitStopOn = !_isHitStopOn;
                break;
            case Key.K:
                _isShakeOn = !_isShakeOn;
                break;
            case Key.R:
                _hits = _misses = 0;
                _recentHits.Clear();
                break;
        }
    }

    // ---- 이동·구르기 ----

    private static Vector3 DirectionOf(Key key) => key switch
    {
        Key.W => Vector3.Forward,
        Key.S => Vector3.Back,
        Key.A => Vector3.Left,
        _ => Vector3.Right,
    };

    private static Vector3 MoveInput()
    {
        var direction = Vector3.Zero;
        foreach (var key in new[] { Key.W, Key.A, Key.S, Key.D })
        {
            if (Input.IsKeyPressed(key))
            {
                direction += DirectionOf(key);
            }
        }

        return direction.LengthSquared() > 0 ? direction.Normalized() : Vector3.Zero;
    }

    private void UpdateMove(float dt)
    {
        var direction = MoveInput();
        if (direction == Vector3.Zero)
        {
            if (_now >= _settleUntil)
            {
                _player.Play(_kit.Idle, blend: 0.15);
            }

            return;
        }

        _settleUntil = 0;

        var isRunning = Input.IsKeyPressed(Key.Shift);
        _player.Position += direction * (isRunning ? RunSpeed : WalkSpeed) * dt;
        _player.TurnTowards(direction, dt);
        _player.Play(isRunning ? "run" : "walk", blend: 0.12);
    }

    private void TryRoll(Vector3 direction)
    {
        if (_rollT >= 0 && _rollT < RollCancelAt)
        {
            return;
        }

        // 구르기는 기술을 끊는다(회피). 기술 쿨다운은 쓴 그대로 남고, 우클릭 연타는 처음부터.
        EndSkill();
        CancelSpell();
        _chainStep = -1;
        _buffered = -1;
        _rollDir = direction;
        _rollT = 0;
        _player.Facing = SandboxActor.FacingOf(direction);
        if (_kit.DodgeBlink is { } tint)
        {
            Blink(_player.Position + (direction * RollDistance), tint);
            _rollDistance = 0;
            _rollLength = DodgeBlinkSeconds;
            _player.Play("attack", blend: 0.05, shouldRestart: true);
            return;
        }

        _rollDistance = RollDistance;
        _rollLength = _player.ClipLength("roll") / RollAnimSpeed;
        _player.Play("roll", RollAnimSpeed, blend: 0.05, shouldRestart: true);
    }

    private void UpdateRoll(float dt)
    {
        var before = _rollT;
        _rollT += dt / _rollLength;
        var moved = RollProgress(_rollT) - RollProgress(before);
        _player.Position += _rollDir * _rollDistance * (float)moved;

        if (_rollT >= 1)
        {
            _rollT = -1;
        }
        else if (_rollT >= RollCancelAt && MoveInput() != Vector3.Zero)
        {
            _rollT = -1;
            UpdateMove(dt);
        }
    }

    // 처음에 빠르고 끝에 느리게(ease-out), RollMoveUntil 뒤로는 멈춘다.
    private static double RollProgress(double t)
    {
        var x = Math.Clamp(t / RollMoveUntil, 0, 1);
        return 1 - ((1 - x) * (1 - x));
    }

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
        _player.Play(skill.Clip, skill.Speed, blend: 0.05, shouldRestart: true);
    }

    // ---- 마법: 누르고 있으면 조준(범위 표시) → 떼면 고정 → 모으기(Channel) → 시전 클립 → 판정 요청 → Delay 뒤 터짐 ----

    private void BeginAim(Int32 slot, SandboxSkill skill)
    {
        _rollT = -1;
        _aimSlot = slot;
        _aimT = 0;
        _demoReleaseAt = _now + 0.5;
        _aimIndicator = new SandboxIndicator(skill);
        _world.AddChild(_aimIndicator);
        _aimIndicator.Place(AimCast(skill));
        _player.Play("raise", blend: 0.08, shouldRestart: true);
    }

    private SandboxCast AimCast(SandboxSkill skill) =>
        SandboxCast.Aim(skill, _player.Position, _player.Forward, Target());

    private void UpdateAim(float dt)
    {
        var skill = _kit.Slots[_aimSlot];
        var cast = AimCast(skill);
        _aimIndicator?.Place(cast);
        _player.TurnTowards(cast.Direction, dt, 20f);
        _aimT += dt;
        if (_aimT >= _player.ClipLength("raise"))
        {
            // 마법사 idle 클립 = Spell idle(손을 든 채)
            _player.Play("idle", blend: 0.1);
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
            _player.Play("idle", blend: 0.1);
            return;
        }

        StartSkill(skill, _castSlot);
    }

    private void UpdateChannel(float dt)
    {
        _channelLeft -= dt;
        if (MoveInput() != Vector3.Zero)
        {
            _player.FloatText("시전 취소", UiKit.Muted, size: 40);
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
            var from = skill.IsFalling ? cast.Center + new Vector3(-3f, 16f, 2f) : Hand();
            SandboxVfx.Fly(_world, from, cast.Center + new Vector3(0, 0.3f, 0), skill.Delay, skill.Tint,
                skill.IsFalling ? 1.1f : 0.3f);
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
                SandboxVfx.Burst(_world, cast.Center, skill.IsPulling ? skill.AreaRadius * 0.5f : skill.AreaRadius,
                    skill.Tint, skill.IsFalling ? 0.6 : 0.35);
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
        SandboxVfx.Burst(_world, _player.Position, 1.2f, tint, 0.25);
        _player.Position = to;
        KeepApartFromDummy();
        SandboxVfx.Burst(_world, _player.Position, 1.2f, tint, 0.25);
    }

    private Vector3 Hand() => _player.Position + (_player.Forward * 0.5f) + new Vector3(0, HandHeight, 0);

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
            SandboxVfx.Lightning(_world, from, from + (_player.Forward * 4f) + new Vector3(0, -0.6f, 0), skill.Tint, 0);
            return;
        }

        for (var i = 0; i < orderedTargets.Count; i++)
        {
            var to = _targets[orderedTargets[i]] + new Vector3(0, 0.9f, 0);
            SandboxVfx.Lightning(_world, from, to, skill.Tint, i * skill.ChainStep);
            from = to;
        }
    }

    private void SwitchKit()
    {
        EndSkill();
        CancelSpell();
        _rollT = -1;
        _buffered = -1;
        _chainStep = -1;
        Array.Clear(_readyTimes);
        var at = _player.Position;
        var facing = _player.Facing;
        _player.QueueFree();
        _kit = _kit == SandboxKit.Knight ? SandboxKit.Mage : SandboxKit.Knight;
        SpawnPlayer(at, facing);
        _hud.Free();
        _hud = new SandboxHud(this, _main.Theme, _kit);
    }

    private void SpawnPlayer(Vector3 at, float facing)
    {
        _player = new SandboxActor(_main.Models.Create(_kit.Model, CharacterHeight), CharacterHeight, _kit.Loops);
        _world.AddChild(_player);
        _player.Position = at;
        _player.Facing = facing;
        _player.Play(_kit.Idle);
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
                _player.Play("lower", blend: 0.08, shouldRestart: true);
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
            var angle =
                skill.Count > 1 ? Mathf.DegToRad(skill.SpreadDegrees * (((float)i / (skill.Count - 1)) - 0.5f)) : 0f;
            var direction = _player.Forward.Rotated(Vector3.Up, angle);
            var from = _player.Position + (direction * 0.4f);
            var (reach, hits) = _judge.RequestProjectile(_now, skill, from, direction, Targets(), SandboxDummy.Radius);
            Count(hits);

            var stopAt = reach is { } hit && !skill.IsPiercing ? hit : skill.Range;
            var body = model == SandboxKit.Bolt ? SandboxVfx.Orb(skill.Tint, 0.12f) : _main.Models.CreateProp(model);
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
        Spark(dummy.Position + new Vector3(0, 0.9f, 0) + ((hit.From - dummy.Position).Normalized() * 0.3f));

        var nowMs = Time.GetTicksMsec();
        if (_isHitStopOn && hit.HitStop > 0)
        {
            Engine.TimeScale = HitStopTimeScale;
            _hitStopEndMs = Math.Max(_hitStopEndMs, nowMs + (UInt64)(hit.HitStop * 1000));
        }

        if (_isShakeOn && hit.Shake > 0)
        {
            _shakeAmp = Math.Max(_shakeAmp, hit.Shake);
            _shakeEndMs = nowMs + (UInt64)(ShakeSeconds * 1000);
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
        for (var i = 0; i < 10; i++)
        {
            var spark = new MeshInstance3D
            {
                Mesh = new SphereMesh { Radius = 0.04f, Height = 0.08f, RadialSegments = 6, Rings = 3 },
                MaterialOverride = s_sparkMaterial,
                Position = at,
            };
            AddChild(spark);
            var direction = new Vector3((float)GD.RandRange(-1, 1), (float)GD.RandRange(-0.3, 1),
                (float)GD.RandRange(-1, 1)).Normalized();
            var tween = spark.CreateTween().SetParallel();
            tween.TweenProperty(spark, "position", at + (direction * (float)GD.RandRange(0.5, 1.0)), 0.25)
                .SetEase(Tween.EaseType.Out).SetTrans(Tween.TransitionType.Cubic);
            tween.TweenProperty(spark, "scale", Vector3.Zero, 0.25).SetEase(Tween.EaseType.In);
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
        return toDummy.LengthSquared() < 0.0001f || _player.Forward.AngleTo(toDummy.Normalized()) < Mathf.DegToRad(60);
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
                _player.Position =
                    dummy.Position + ((away.LengthSquared() > 0.0001f ? away.Normalized() : Vector3.Back) * minimum);
            }
        }
    }

    private Vector3 AimPoint()
    {
        var mouse = GetViewport().GetMousePosition();
        var origin = _camera.ProjectRayOrigin(mouse);
        var direction = _camera.ProjectRayNormal(mouse);
        return Mathf.Abs(direction.Y) < 0.0001f ? _player.Position + _player.Forward
            : origin + (direction * (-origin.Y / direction.Y));
    }

    private void UpdateCamera(float dt)
    {
        var focus = _player.Position;
        var wanted = focus + (new Vector3(0, 8f, 7.5f) * _zoom);
        _camera.Position = _camera.Position.Lerp(wanted, Mathf.Clamp(dt * 8f, 0f, 1f));
        _camera.LookAt(focus + new Vector3(0, 1f, 0), Vector3.Up);

        var nowMs = Time.GetTicksMsec();
        if (nowMs < _shakeEndMs)
        {
            var left = (_shakeEndMs - nowMs) / (float)(ShakeSeconds * 1000);
            _camera.Position +=
                new Vector3((float)GD.RandRange(-1, 1), (float)GD.RandRange(-1, 1), 0) * _shakeAmp * left;
        }
        else
        {
            _shakeAmp = 0;
        }
    }

    private void UpdateHud()
    {
        for (var i = 0; i < _remainingCooldowns.Length; i++)
        {
            _remainingCooldowns[i] = Math.Max(0, _readyTimes[i] - _now);
        }

        while (_recentHits.Count > 0 && _now - _recentHits.Peek().At > 5)
        {
            _recentHits.Dequeue();
        }

        var dps = _recentHits.Sum(entry => entry.Damage) / 5.0;
        var chain = _skill is not null && _skillSlot < 0 && _kit.BasicSkills.Length > 1
            ? $" · 우클릭 {_chainStep + 1}단 {_skill.Name}" : string.Empty;
        if (_channelLeft >= 0)
        {
            chain = $" · {_cast.Skill.Name} 모으는 중 {_channelLeft:0.0}초";
        }
        var status = $"왕복 지연 {s_latencies[_latencyIndex] * 1000:0}ms · 히트스톱 {(_isHitStopOn ? "켬" : "끔")} · 흔들림 " +
            $"{(_isShakeOn ? "켬" : "끔")}\n"
            + $"맞힘 {_hits} · 빗나감 {_misses} · 최근 5초 DPS {dps:0.0}{chain}";
        var active = _aimSlot >= 0 ? _aimSlot : _channelLeft >= 0 ? _castSlot : _skillSlot;
        _hud.Update(_remainingCooldowns, active, status);
    }

    // --sandbox-demo: 우클릭 3번 → 기술 전부(떨어져서 쓰는 것은 떨어져서, 마법은 0.5초 조준 뒤 뗀다) → 구르기를 되풀이한다(스크린샷·자동 확인용).
    private void RunDemo()
    {
        if (_now < _nextDemoAt || !CanAct())
        {
            return;
        }

        _nextDemoAt = _now + DemoGap;
        var basics = 3;
        var step = _demoStep++ % (basics + _kit.Slots.Length + 1);
        if (step == basics + _kit.Slots.Length)
        {
            TryRoll(Vector3.Left);
            return;
        }

        var input = step < basics ? Basic : step - basics;
        var skill = input >= 0 ? _kit.Slots[input] : _kit.BasicSkills[0];
        var distance = skill.Area == SandboxArea.Cone ? 4f
            : skill.Projectile is not null || skill.IsAimed || skill.IsChain
            ? 7f : 1.4f;
        _player.Position = _dummies[0].Position + new Vector3(0, 0, distance);
        if (input >= 0)
        {
            // 시연은 쿨다운을 기다리지 않는다
            _readyTimes[input] = 0;
        }

        Use(input);
    }
}
