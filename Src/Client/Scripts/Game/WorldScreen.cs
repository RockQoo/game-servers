using System.Diagnostics;
using GameClient.Game.Fx;
using GameClient.Net;
using Godot;

namespace GameClient.Game;

/// <summary>
/// 걸어 다니며 서버를 확인하는 화면. 누가 보이는지는 서버가 정한다: 출현 통지로 만들고 사라짐 통지로 지우며, 모르는 유닛의 이동은 버린다.
/// 서 있어도 1초마다 좌표를 다시 보내는 것은 HUD 의 "서버 확인 좌표"를 살아 있게 하려는 것이다.
/// 자동 순회(<c>--tour</c>, F2) 중에는 사거리 안의 가장 가까운 몬스터를 자동으로 때린다.
/// </summary>
public partial class WorldScreen : Node, IPacketScreen
{
    // 서버 좌표 1 = 0.25m.
    private const float WorldScale = 0.25f;

    // 서버 틱(50ms)과 같다
    private const double MoveSendInterval = 0.05;
    // 서 있어도 좌표를 다시 알린다
    private const double HeartbeatInterval = 1.0;
    private const double PingInterval = 1.0;
    private const double AutoAttackInterval = 0.2;
    // --reflect: 이 거리 안에 몬스터가 오면 켠다(사냥터 몹 어그로 10~12 안)
    private const float ReflectNear = 10f;
    // 서버 틱 x 3
    private const double StandStillBeforeCast = 0.15;
    private const double PickupRetryInterval = 0.5;
    private const float LootDetourRange = 25f;
    // 존이 바뀐 뒤 새 존의 출현 통지를 기다리는 시간(안 온 것은 지운다)
    private const double ViewRefreshGrace = 0.5;
    private const float CharacterHeight = 1.7f;
    // 룻은 캐릭터 키의 이 비율 높이(가슴)로 날아간다
    private const float LootFlyHeightRatio = 0.6f;
    // 얻은 것 글자는 룻 색보다 밝게
    private const float GainColorLighten = 0.2f;
    // 아직 보낸 적 없음(언제 비교해도 간격이 지났다)
    private const Int32 LongAgoSeconds = -10;
    private const Int32 MsPerSecond = 1000;
    private const Int64 SecondsPerHour = 3600L;
    // 이름표의 플레이어 번호는 뒤 네 자리만
    private const Int32 ShortIdModulo = 10000;
    // 작은 존에서 순회 점을 가운데에서 비키는 거리는 한 변의 1/4 까지
    private const Int32 TourOffsetZoneDivisor = 4;
    // 회피 거리를 꽉 채우면 float 오차로 서버 상한을 넘을 수 있다
    private const float DodgeDistanceMargin = 0.01f;
    // 밀린 직후 회피 입력을 잠깐 막는다
    private const double KnockDodgeLockSeconds = 0.2;
    // 무적이 끝난 직후 온 피해 0 통지도 피한 것으로 센다(판정과 통지 사이 지연)
    private const double DodgedHitGraceSeconds = 0.5;
    private const double AutoDodgeIntervalSeconds = 2.5;
    // 쓰러진 다른 유닛은 흐리게
    private const float DeadFade = 0.35f;

    private const Int32 CameraFov = 55;
    private static readonly Vector3 s_cameraOffset = new(0, 13f, 12f);
    private const float ZoomStep = 0.15f;
    // 카메라가 이 거리보다 멀어지면 표식을 그만큼 키운다
    private const float MarkerScaleDistance = 16f;
    private const float CameraFollowRate = 6f;

    private readonly Main _main;
    private readonly LoginInfo _login;
    private readonly ClassSpec _myClass;
    private readonly Dictionary<Int64, Remote> _others = [];
    private readonly NameplateSettings _nameplates = new();
    private readonly Dictionary<Int64, (LootView View, float X, float Y, UInt16 Type)> _loots = [];
    private readonly Dictionary<Int64, double> _pickupSentTimes = [];
    private readonly Dictionary<Int64, Packets.MailInfo> _mails = [];
    private Int32 _mailsCutAtEnter;
    private bool _hasSnapshot;

    /// <summary>화면에 둔 다른 플레이어·몬스터·룻 수. --fps-log 줄에 같이 찍는다.</summary>
    public string VisibleUnitCounts =>
        $"players={_others.Values.Count(unit => unit.Kind == UnitKind.Player)} " +
            $"monsters={_others.Values.Count(unit => unit.Kind == UnitKind.Monster)} loots={_loots.Count}";
    private readonly SortedDictionary<Int32, Int32> _pickupRejectCodes = [];
    private readonly HashSet<Int64> _seenOtherIds = [];
    private readonly HashSet<Int64> _seenMonsterIds = [];
    private readonly HashSet<Int64> _seenGhostIds = [];
    private readonly HashSet<Int64> _unconfirmedIds = [];
    private double _unconfirmedUntil;
    // _mySkills 와 같은 번호
    private readonly double[] _skillReadyTimes;
    // 시전이 끝나기 전엔 다른 기술을 보내지 않는다(서버가 Casting 으로 거절)
    private readonly CastLock _cast = new();
    private readonly SelfSkillCooldown _selfSkill = new();
    private double _steppedAt = -10;

    // 화면 동기 측정: 다른 유닛의 공격 결과보다 그 시전·투사체 통지를 얼마나 먼저 받았나.
    // 예고 하나는 공격 한 번에만 짝짓는다(범위 기술은 한 시전에 결과가 여럿 온다).
    private readonly SkillWarnings _warnings = new();
    private Int32 _skillNotifies;
    private Int32 _othersAttacks;
    private Int32 _warnedAttacks;
    private double _leadSumMs;
    private Int32 _myCastsCanceled;
    private readonly List<UInt32> _visitedZoneIds = [];
    private readonly Stopwatch _clock = Stopwatch.StartNew();

    private Camera3D _camera = null!;
    private Node3D _actors = null!;
    private AoiOverlay _aoi = null!;
    private CombatOverlay _combat = null!;
    private SkillEffects _skillEffects = null!;
    private HitFeel _hitFeel = null!;
    private readonly AttackPrediction _prediction = new();
    // P
    private bool _isPvpOn;
    private CharacterView? _mine;
    private Hud _hud = null!;

    private bool _hasEntered;
    private Int64 _myId;
    private Int32 _myHp;
    // 서버와 같은 셈(직업 HP x 레벨 hp_pct). 레벨 업 통지가 오면 서버 값으로 덮는다
    private Int32 _myMaxHp;
    private Packets.LevelInfo _myLevel;
    private Int32 _levelUps;
    // 최대 레벨에서 버려진 양은 빠진다
    private Int64 _expGained;
    private double _autoAttackAt;
    private Int32 _attacksSent;
    private Int32 _hits;
    private Int32 _hitsAcross;
    private Int32 _kills;
    private Int32 _deaths;
    private readonly SortedDictionary<Byte, Int32> _rejectCounts = [];
    private UInt32 _zoneId;
    private float _x, _y;
    private float _serverX = float.NaN, _serverY = float.NaN;
    private readonly MoveCorrection _moveCorrection = new();
    private bool _isMoveDirty;
    private double _moveSentAt = -10;
    private double _pingSentAt = -10;
    private double _rttMs = -1;
    // 카메라 배율(휠)을 평소(가까이)와 F3 시야 보기(5x5 가 다 들어오게)로 따로 기억한다.
    private const float MinZoom = 0.4f;
    private const float MaxZoom = 4f;
    private float _playZoom = 0.9f;
    private float _aoiZoom = 2.2f;
    private const float CameraTurnPerPixel = 0.008f;
    // 우클릭 끌기로 도는 세로축 각(라디안), 0 = 북쪽을 보는 처음 방향
    private float _cameraYaw;
    private bool _isTouring;
    private bool _hasReachedGoto;
    private Int32 _tourIndex;

    // 존 가운데에서 한 칸(25) 비킨 점이라 몬스터 줄 위를 지나며 싸운다.
    // zones.csv 배치에서 만든다(존 수·번호를 가정하지 않는다). 작은 존에서는 비키는 거리를 한 변의 1/4 로 줄인다:
    // 목표가 존 밖이면 닿지 못해 순회가 멈춘다.
    private readonly (float X, float Y)[] _tourPoints = [.. TourZones().Select(zone =>
    {
        var offset = Mathf.Min(AoiOverlay.CellSize, ZoneLayout.ZoneSize / TourOffsetZoneDivisor);
        return (ZoneLayout.CenterOf(zone).X - offset, ZoneLayout.CenterOf(zone).Y - offset);
    })];
    private bool _hasGreeted;
    private Int32 _handoffs;
    private Int32 _chatsReceived;
    private Int32 _lootsSeen;
    private Int32 _pickupsSent;
    private Int32 _pickedGold;
    private Int32 _pickedItems;
    // 처치 즉시 지급(requestPacketId 0 인 작업 결과)
    private Int32 _grantedGold;
    private Int32 _grantedItems;
    private Int32 _reflectKills;
    private Int32 _knockbacks;
    private Int32 _knockedMe;
    private Int32 _casterMovedMe;
    private Int32 _dodges;
    private Int32 _dodgedHits;
    private double _dodgeReadyAt;
    private double _dodgeLockUntil;
    private double _dodgeInvulnUntil;
    private double _nextAutoDodgeAt;
    private Int32 _autoDodgeSide = 1;
    private Key _lastTapKey;
    private double _lastTapAt = -10;

    // 서버 쿨다운(받은 시각 기준)보다 조금 길게: 보낸 간격이 네트워크에서 좁혀져 도착해도 거절되지 않게.
    private const double DodgeCooldownSeconds = (Packets.DodgeCooldownMs / 1000.0) + 0.05;
    // 구르는 동안 걷기 입력을 막는다(연출 길이)
    private const double DodgeLockSeconds = 0.4;
    private const double DoubleTapSeconds = 0.25;
    // Now 기준
    private double _reflectUntil;
    private Int32 _reflectShownSeconds = -1;
    // 서버가 처음 알려 주기 전엔 모른다
    private Int64 _gold = -1;

    public WorldScreen(Main main, LoginInfo login)
    {
        _main = main;
        _login = login;
        _myClass = ClassOf((Byte)login.Class) ?? GameData.Instance.Get<ClassSpec>((UInt32)CharacterClass.Knight)!.Value;
        _mySkills = [.. _myClass.BasicSkills, .. _myClass.QuickSkills];
        _skillReadyTimes = new double[_mySkills.Count];
        _myLevel = login.Level;
        _myMaxHp = MaxHpFor(_myLevel);
        _myHp = _myMaxHp;
        _myMaxMp = MaxMpFor(_myLevel);
        _myMp = _myMaxMp;
        _isTouring = main.Options.IsTourEnabled;
        _isPvpOn = main.Options.IsPvpEnabled;
    }

    private double Now => _clock.Elapsed.TotalSeconds;

    public (float X, float Y) MyPosition => (_x, _y);
    public bool HasEntered => _hasEntered;
    public UInt32 ZoneId => _zoneId;
    public IEnumerable<(float X, float Y, bool Fresh)> OtherPositions =>
        _others.Values.Where(o => o.Kind == UnitKind.Player).Select(o => (o.X, o.Y, true));

    public override void _Ready()
    {
        var world = new Node3D();
        AddChild(world);
        Scenery.AddSkyAndSun(world);
        BuildGround(world, _main.Models);
        _aoi = new AoiOverlay(WorldScale) { Visible = _main.Options.IsAoiEnabled };
        world.AddChild(_aoi);
        _combat = new CombatOverlay(WorldScale, _myClass);
        world.AddChild(_combat);
        _skillEffects = new SkillEffects(WorldScale);
        world.AddChild(_skillEffects);
        _skillFx = new SkillFx(_main.Models, WorldScale);
        world.AddChild(_skillFx);
        _hitFeel = new HitFeel(world);
        AddChild(_hitFeel);
        _actors = new Node3D();
        world.AddChild(_actors);
        BuildNpcs();
        _pathMarkers = new Node3D();
        world.AddChild(_pathMarkers);
        _isBotPanelOn = _main.Options.IsBotPanelEnabled;
        _camera = new Camera3D { Fov = CameraFov };
        world.AddChild(_camera);

        BuildHud();
        _main.Summary = () => _hasEntered ? BuildSummary() : null;
        UpdateCamera(1f);
    }

    /// <summary>HUD를 붙이고 기술 창·퀵슬롯을 채운 뒤 접속 안내를 띄운다.</summary>
    private void BuildHud()
    {
        _hud = new Hud(this, _main, _login);
        AddChild(_hud);
        _hud.SetSkills(_myClass);
        LoadQuickSlots();
        _hud.AddSystemLine($"{_login.Name}({_myClass.Name})(으)로 로그인했습니다. {ControlsHint()}. 존 배정을 기다립니다...");
    }

    public override void _ExitTree() => _main.Summary = null;

    private CharacterView? ViewOf(Int64 unitId) => unitId == _myId ? _mine : _others.GetValueOrDefault(unitId)?.View;

    private string MyLabel() => $"{_login.Name}{ClassTag(_myClass)}{LevelTag(_myLevel.Level)}  HP " +
        $"{_myHp}{(_myMaxMp > 0 ? $"  MP {_myMp}" : string.Empty)}{ReflectTag()}";

    private static string LevelTag(Byte level) => level > 0 ? $" Lv {level}" : string.Empty;

    private static ClassSpec? ClassOf(Byte classId) => GameData.Instance.Get<ClassSpec>(classId);

    private static string ClassTag(ClassSpec? spec) => spec is { } known ? $" [{known.Name}]" : string.Empty;

    private string ControlsHint() =>
        $"좌클릭 {string.Join(" → ", _myClass.BasicSkills.Select(skill => skill.Name))} · 1~0 퀵슬롯 · K 기술 창";

    // ---- 프레임 ----

    public override void _Process(double delta)
    {
        if (!_hasEntered || _main.Link is not { IsConnected: true } link)
        {
            return;
        }

        var dt = (float)delta;
        MoveLocal(dt);
        _mine!.MoveTo(ToWorld(_x, _y));

        var now = Now;
        if (now - _moveSentAt >= HeartbeatInterval)
        {
            _isMoveDirty = true;
        }

        if (_isMoveDirty && now - _moveSentAt >= MoveSendInterval)
        {
            link.Send(PacketId.C2ZMove, Packets.Move(_x, _y));
            _hud.IncrementSent();
            _moveSentAt = now;
            _isMoveDirty = false;
        }

        if (now - _pingSentAt >= PingInterval)
        {
            link.Send(PacketId.C2ZEcho, Packets.Echo(Stopwatch.GetTimestamp()));
            _hud.IncrementSent();
            _pingSentAt = now;
        }

        if (_isTouring && !_hasGreeted)
        {
            _hasGreeted = true;
            SendChat($"안녕하세요, {_login.Name}입니다");
        }

        if (_main.Options.IsDodgeEnabled && _hasReachedGoto && now >= _nextAutoDodgeAt)
        {
            // 확인용: 제자리 전투 중 좌우로 번갈아 피한다(돌아오도록 방향을 바꾼다).
            _nextAutoDodgeAt = now + AutoDodgeIntervalSeconds;
            TryDodge(new Vector2(_autoDodgeSide, 0));
            _autoDodgeSide = -_autoDodgeSide;
        }

        if ((_isTouring || _main.Options.IsFightEnabled) && now - _autoAttackAt >= AutoAttackInterval)
        {
            _autoAttackAt = now;
            AutoAttack();
        }

        UpdateBasicAttackBuffer();
        RefreshQuickSlots();

        if (_main.Options.IsReflectEnabled)
        {
            TryAutoReflect();
        }

        RefreshReflectLabel();

        TryPickupNearby(now);
        UpdateBotPanel();
        UpdateNpcs(dt);
        UpdateShopDemo();
        _hud.SetResources(_myHp, _myMaxHp, _myMp, _myMaxMp);

        if (_unconfirmedIds.Count > 0 && now >= _unconfirmedUntil)
        {
            foreach (var stale in _unconfirmedIds.ToArray())
            {
                OnUnitDisappear(stale);
            }
        }

        // 서버가 격자에 넣는 좌표는 서버가 확인한 좌표다.
        _aoi.Follow(float.IsNaN(_serverX) ? _x : _serverX, float.IsNaN(_serverY) ? _y : _serverY);
        _combat.Follow(_mine.Position);
        UpdateCamera(dt);
        // 매 프레임이라 사전을 바로 돌아 할당 없이 센다.
        var sight = new SightCounts(0, 0, _loots.Count, 0);
        foreach (var other in _others.Values)
        {
            sight = sight.Add(other.Kind, other.Zone, _zoneId);
        }
        _hud.Refresh(_x, _y, _serverX, _serverY, _rttMs, sight, _isTouring);
    }

    public void SendChat(string text)
    {
        if (text.Trim().Length > 0 && _main.Link is { IsConnected: true } link)
        {
            link.Send(PacketId.C2ZChat, Packets.Chat(text.Trim()));
            _hud.IncrementSent();
        }
    }

    public void ReturnToLogin() => _main.ShowLogin(string.Empty);

    private static IEnumerable<UInt32> TourZones() =>
        ZoneLayout.Ids.OrderBy(zone => ZoneLayout.CellOf(zone).Row)
            .ThenBy(zone => ZoneLayout.CellOf(zone).Row % 2 == 0 ? ZoneLayout.CellOf(zone).Column
                : -ZoneLayout.CellOf(zone).Column);

    private float Zoom
    {
        get => _aoi.Visible ? _aoiZoom : _playZoom;
        set
        {
            if (_aoi.Visible)
            {
                _aoiZoom = value;
            }
            else
            {
                _playZoom = value;
            }
        }
    }

    /// <summary>화면 기준 입력(x 오른쪽, y 위쪽)을 카메라가 돈 만큼 돌려 월드 좌표 방향으로.</summary>
    private Vector2 ScreenToGround(Vector2 input)
    {
        // 월드 (x, y) 는 3D (x, 0, -y) 라 3D 세로축 회전 θ 가 월드 평면에서는 같은 θ 반시계 회전이다.
        var (sin, cos) = Mathf.SinCos(_cameraYaw);
        return new Vector2((input.X * cos) - (input.Y * sin), (input.X * sin) + (input.Y * cos));
    }

    private void UpdateCamera(float dt)
    {
        var focus = _mine?.Position ?? ToWorld(ZoneLayout.WorldMaxX / 2, ZoneLayout.WorldMaxY / 2);
        var wanted = focus + (s_cameraOffset * Zoom).Rotated(Vector3.Up, _cameraYaw);
        // 목표가 아니라 따라가는 중인 실제 거리로 정해 줌을 바꿀 때 같이 자연스럽게 변한다.
        var markerScale = Mathf.Clamp(_camera.Position.DistanceTo(focus) / MarkerScaleDistance, 1f, 2.5f);
        _mine?.SetMarkerScale(markerScale);
        foreach (var other in _others.Values)
        {
            other.View.SetMarkerScale(markerScale);
        }

        _camera.Position = _camera.Position.Lerp(wanted, Mathf.Clamp(dt * CameraFollowRate, 0f, 1f));
        _camera.LookAt(focus + new Vector3(0, 1f, 0), Vector3.Up);
        // 바라보는 방향을 정한 뒤 화면 평면으로 흔든다
        _camera.Position += _camera.Basis * _hitFeel.ShakeOffset();
    }

    private string BuildSummary() =>
        $"class={_myClass.Key} maxHp={_myMaxHp} level={_myLevel.Level} exp={_myLevel.Exp} expGained={_expGained} " +
        $"levelUps={_levelUps} zones={string.Join(">", _visitedZoneIds)} handoffs={_handoffs} " +
        $"othersSeen={_seenOtherIds.Count} " +
        $"chats={_chatsReceived} rttMs={_rttMs:F1} " +
        $"serverConfirmed={(!float.IsNaN(_serverX)).ToString().ToLowerInvariant()} " +
        $"monstersSeen={_seenMonsterIds.Count} ghostsSeen={_seenGhostIds.Count} attacks={_attacksSent} hits={_hits} " +
        $"hitsAcross={_hitsAcross} kills={_kills} deaths={_deaths} " +
        $"rejected={string.Join(",", _rejectCounts.Select(pair => $"{RejectName(pair.Key)}:{pair.Value}"))} " +
        $"moveCorrected={_moveCorrection.Describe()} " +
        $"lootsSeen={_lootsSeen} pickups={_pickupsSent} pickedGold={_pickedGold} pickedItems={_pickedItems} " +
        $"grantedGold={_grantedGold} grantedItems={_grantedItems} " +
        $"reflectKills={_reflectKills} knockbacks={_knockbacks} knockedMe={_knockedMe} " +
        $"casterMoves={_casterMovedMe} dodges={_dodges} " +
        $"dodgedHits={_dodgedHits} gold={_gold} " +
        $"bag={_bag.Describe()} " +
        $"pickupRejected={string.Join(",", _pickupRejectCodes.Select(pair => $"{pair.Key}:{pair.Value}"))} " +
        $"skillNotifies={_skillNotifies} myCastsCanceled={_myCastsCanceled} othersAttacks={_othersAttacks} " +
        $"warned={_warnedAttacks} " +
        $"leadMs={(_warnedAttacks > 0 ? _leadSumMs / _warnedAttacks : 0):F0} {_prediction.Describe()} {BotSummary()} " +
        $"{ShopSummary()}";

    /// <summary>서버 y 가 클수록 화면 안쪽(-Z)이다.</summary>
    public static Vector3 ToWorld(float x, float y) => new(x * WorldScale, 0, -y * WorldScale);
}
