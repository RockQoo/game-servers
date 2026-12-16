using GameClient.Game;
using Godot;

namespace GameClient.Sandbox;

/// <summary>
/// 서버 없이 전투 손맛을 맞추는 화면(<c>-- --sandbox</c>). 판정은 <see cref="SandboxJudge"/>(가짜 서버) 한 곳이고,
/// 여기는 입력 즉시 내 동작을 틀고 판정 결과가 오면 피격 연출만 한다 -- 서버에 붙일 때 판정 자리만 바꾸려고.
/// 거리 단위는 m(게임 화면은 서버 좌표 1 = 0.25m). 조정 값(움직임·타이밍·연출 수치)은 CombatSandbox.Tuning.cs 에 모았다.
/// </summary>
public sealed partial class CombatSandbox : Node
{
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
            Mesh = new PlaneMesh { Size = new Vector2(GroundSize, GroundSize) },
            MaterialOverride = new StandardMaterial3D { AlbedoColor = new Color("#3d4a35"), Roughness = 1 },
        });
        // 움직임이 보이게 둘레에 소품을 흩어 둔다.
        foreach (var (model, at) in new[] { ("rock_medium", s_rockMediumAt), ("crate", s_crateAt),
            ("barrel", s_barrelAt), ("rock_small", s_rockSmallAt), ("fence", s_fenceAt), ("bush", s_bushAt) })
        {
            var prop = _main.Models.CreateProp(model);
            prop.Position = at;
            _world.AddChild(prop);
        }

        SpawnPlayer(new Vector3(0, 0, PlayerStartZ), SandboxActor.FacingOf(Vector3.Forward));

        // 첫 허수아비(가운데)가 시연의 과녁이다. 나머지는 범위·연쇄가 여럿을 맞히는지 보려고 연쇄 거리(5m) 안에 둔다.
        foreach (var home in new[] { Vector3.Zero, s_leftDummyHome, s_rightDummyHome, s_backDummyHome })
        {
            var dummy = new SandboxDummy(
                new SandboxActor(_main.Models.Create("kobold", DummyHeight), DummyHeight, ["idle", "walk"]), home);
            _world.AddChild(dummy);
            dummy.FaceTowards(_player.Position);
            _dummies.Add(dummy);
        }

        _aimMarker = new MeshInstance3D
        {
            Mesh = new TorusMesh
            {
                InnerRadius = AimMarkerInnerRadius,
                OuterRadius = AimMarkerOuterRadius,
                Rings = AimMarkerRings,
            },
            MaterialOverride = new StandardMaterial3D
            {
                AlbedoColor = new Color(1, 1, 1, AimMarkerAlpha),
                ShadingMode = BaseMaterial3D.ShadingModeEnum.Unshaded,
                Transparency = BaseMaterial3D.TransparencyEnum.Alpha
            },
            Scale = new Vector3(1, AimMarkerFlatScale, 1),
        };
        _world.AddChild(_aimMarker);

        _camera = new Camera3D { Fov = CameraFov };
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
        _aimMarker.Position = AimPoint() + new Vector3(0, AimMarkerLift, 0);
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
                _zoom = Mathf.Clamp(_zoom - ZoomStep, MinZoom, MaxZoom);
                break;
            case InputEventMouseButton { Pressed: true, ButtonIndex: MouseButton.WheelDown }:
                _zoom = Mathf.Clamp(_zoom + ZoomStep, MinZoom, MaxZoom);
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
                var last = _lastTapTimes.GetValueOrDefault(key, LongAgoSeconds);
                _lastTapTimes[key] = _now;
                if (_now - last <= DoubleTapWindow)
                {
                    // 세 번째 누름이 또 구르기가 되지 않게
                    _lastTapTimes[key] = LongAgoSeconds;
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

    private void UpdateCamera(float dt)
    {
        var focus = _player.Position;
        var wanted = focus + (s_cameraOffset * _zoom);
        _camera.Position = _camera.Position.Lerp(wanted, Mathf.Clamp(dt * CameraFollowRate, 0f, 1f));
        _camera.LookAt(focus + new Vector3(0, 1f, 0), Vector3.Up);

        var nowMs = Time.GetTicksMsec();
        if (nowMs < _shakeEndMs)
        {
            var left = (_shakeEndMs - nowMs) / (float)(ShakeSeconds * MsPerSecond);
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

        while (_recentHits.Count > 0 && _now - _recentHits.Peek().At > DpsWindowSeconds)
        {
            _recentHits.Dequeue();
        }

        var dps = _recentHits.Sum(entry => entry.Damage) / (double)DpsWindowSeconds;
        var chain = _skill is not null && _skillSlot < 0 && _kit.BasicSkills.Length > 1
            ? $" · 우클릭 {_chainStep + 1}단 {_skill.Name}" : string.Empty;
        if (_channelLeft >= 0)
        {
            chain = $" · {_cast.Skill.Name} 모으는 중 {_channelLeft:0.0}초";
        }
        var status = $"왕복 지연 {s_latencies[_latencyIndex] * MsPerSecond:0}ms · "
            + $"히트스톱 {(_isHitStopOn ? "켬" : "끔")} · 흔들림 {(_isShakeOn ? "켬" : "끔")}\n"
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
        var distance = skill.Area == SandboxArea.Cone ? DemoConeDistance
            : skill.Projectile is not null || skill.IsAimed || skill.IsChain
            ? DemoRangedDistance : DemoMeleeDistance;
        _player.Position = _dummies[0].Position + new Vector3(0, 0, distance);
        if (input >= 0)
        {
            // 시연은 쿨다운을 기다리지 않는다
            _readyTimes[input] = 0;
        }

        Use(input);
    }
}
