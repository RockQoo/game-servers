using System.Diagnostics;
using GameClient.Net;
using GameClient.Ui;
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
    private const Int32 Key4SkillSlot = 3;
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
    private readonly double[] _skillReadyTimes = new double[ClassTable.MaxSkills];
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

        _hud = new Hud(this, _main, _login);
        AddChild(_hud);
        _hud.AddSystemLine($"{_login.Name}({_myClass.Name})(으)로 로그인했습니다. 기술 {SkillKeys()}. 존 배정을 기다립니다...");
        _main.Summary = () => _hasEntered ? BuildSummary() : null;
        UpdateCamera(1f);
    }

    public override void _ExitTree() => _main.Summary = null;

    // ---- 패킷 ----

    public void OnPacket(InboundPacket packet)
    {
        _hud.CountReceived();
        switch (packet.Id)
        {
            case PacketId.Z2CEnterZoneNotify:
                if (Packets.TryReadEnterZone(packet.BodyBytes, out var playerId, out var zoneId))
                {
                    OnEnterZone(playerId, zoneId);
                }

                break;

            case PacketId.Z2CPlayerSnapshot:
                if (Packets.TryReadPlayerSnapshot(packet.BodyBytes, out var snapshotLevel, out var snapshotGold,
                    out var items, out var totalMails, out var mails))
                {
                    OnSnapshot(snapshotLevel, snapshotGold, items, totalMails, mails);
                }

                break;

            case PacketId.Z2CMoveNotify:
                if (Packets.TryReadMoves(packet.BodyBytes, out var moves))
                {
                    foreach (var move in moves)
                    {
                        OnMoveNotify(move.UnitId, move.Position.X, move.Position.Y);
                    }
                }

                break;

            case PacketId.Z2CMoveCorrect:
                if (_moveCorrection.OnCorrect(packet.BodyBytes, SendCorrectedMove) is { } corrected)
                {
                    OnMoveCorrect(corrected.X, corrected.Y);
                }

                break;

            case PacketId.Z2CUnitAppear:
                if (Packets.TryReadUnitAppear(packet.BodyBytes, out var units))
                {
                    foreach (var unit in units)
                    {
                        OnUnitAppear(unit);
                    }
                }

                break;

            case PacketId.Z2CUnitDisappear:
                if (Packets.TryReadUnitDisappear(packet.BodyBytes, out var goneUnitIds))
                {
                    foreach (var unitId in goneUnitIds)
                    {
                        OnUnitDisappear(unitId);
                    }
                }

                break;

            case PacketId.Z2CAttackNotify:
                if (Packets.Z2CAttackNotify.TryRead(packet.BodyBytes, out var attack))
                {
                    OnAttack(attack.Attacker, attack.Target, attack.Damage, attack.TargetHp, attack.Skill,
                        ((attack.AttackerAt.X, attack.AttackerAt.Y), (attack.TargetAt.X, attack.TargetAt.Y)),
                        attack.ZoneId);
                    if (attack.KnockTo != attack.TargetAt)
                    {
                        OnKnockBack(attack.Target, attack.KnockTo.X, attack.KnockTo.Y);
                    }
                }

                break;

            case PacketId.Z2CSkillNotify:
                if (Packets.Z2CSkillNotify.TryRead(packet.BodyBytes, out var skillNotify))
                {
                    OnSkillNotify(skillNotify);
                }

                break;

            case PacketId.Z2CAttackRejected:
                if (Packets.TryReadAttackRejected(packet.BodyBytes, out var refused, out var refusedSkill,
                    out var reason))
                {
                    _rejectCounts[reason] = _rejectCounts.GetValueOrDefault(reason) + 1;
                    // 미리 막아 둔 시전 기술이 거절되면 CastStart 가 오지 않는다.
                    _cast.OnRejected(refusedSkill);
                    if (_prediction.OnRejected(refusedSkill))
                    {
                        _mine?.CancelAttack();
                    }

                    if (_selfSkill.OnRejected(refusedSkill, reason, Now) is { } restore)
                    {
                        // 서버가 쓰지 않은 쿨다운을 되돌린다(Cooldown 이면 잠시 뒤 다시)
                        _skillReadyTimes[restore.Slot] = restore.ReadyAt;
                    }
                    else if (AttackCooldown.OnRejected(_myClass.Skills, _skillReadyTimes, refusedSkill, reason,
                        Now) is { } retry)
                    {
                        // Cooldown 거절은 지연 차이라 잠시 뒤 다시
                        _skillReadyTimes[retry.Slot] = retry.ReadyAt;
                    }

                    if (ViewOf(refused) is { } refusedView)
                    {
                        _combat.ShowRejected(_mine!.Position, refusedView.Position);
                    }

                    if (!_isTouring)
                    {
                        _hud.AddSystemLine($"서버가 공격을 거절했습니다: {RejectName(reason)}");
                    }
                }

                break;

            case PacketId.Z2CLevelUpNotify:
                if (Packets.TryReadLevelUp(packet.BodyBytes, out var leveled, out var newLevel, out var levelHp,
                    out var levelMaxHp))
                {
                    OnLevelUp(leveled, newLevel, levelHp, levelMaxHp);
                }

                break;

            case PacketId.Z2CRespawnNotify:
                if (Packets.TryReadRespawn(packet.BodyBytes, out var revived, out var rx, out var ry, out var hp))
                {
                    OnRespawn(revived, rx, ry, hp);
                }

                break;

            case PacketId.Z2CChatNotify:
                if (Packets.TryReadChat(packet.BodyBytes, out var sender, out var text))
                {
                    _chatsReceived++;
                    var who = sender == _myId ? _login.Name : $"#{sender}";
                    _hud.AddChatLine(who, text, sender == _myId);
                }

                break;

            case PacketId.Z2CTaskResult:
                if (Packets.TryReadTaskResult(packet.BodyBytes, out var errorCode, out var requestPacketId,
                    out var tasks))
                {
                    OnTaskResult(errorCode, requestPacketId, tasks);
                }

                break;

            case PacketId.Z2CBotStateNotify:
                if (Packets.Z2CBotStateNotify.TryRead(packet.BodyBytes, out var botState))
                {
                    OnBotStateNotify(botState);
                }

                break;

            case PacketId.W2COfflineStart:
                if (Packets.W2COfflineStart.TryRead(packet.BodyBytes, out var offlineStart))
                {
                    OnOfflineStartResult(offlineStart.ErrorCode);
                }

                break;

            case PacketId.Z2CHpNotify:
                if (Packets.Z2CHpNotify.TryRead(packet.BodyBytes, out var hpNotify))
                {
                    OnHpNotify(hpNotify);
                }

                break;

            case PacketId.Z2CMpNotify:
                if (Packets.Z2CMpNotify.TryRead(packet.BodyBytes, out var mpNotify))
                {
                    OnMpNotify(mpNotify);
                }

                break;

            case PacketId.Z2CNpcShopBuyResult:
                if (Packets.Z2CNpcShopBuyResult.TryRead(packet.BodyBytes, out var buyResult))
                {
                    OnShopBuyResult(buyResult);
                }

                break;

            case PacketId.Z2CNpcShopSellResult:
                if (Packets.Z2CNpcShopSellResult.TryRead(packet.BodyBytes, out var sellResult))
                {
                    OnShopSellResult(sellResult);
                }

                break;

            case PacketId.Z2CItemUseResult:
                if (Packets.Z2CItemUseResult.TryRead(packet.BodyBytes, out var useResult))
                {
                    OnItemUseResult(useResult);
                }

                break;

            case PacketId.Z2CEcho:
                if (Packets.TryReadEcho(packet.BodyBytes, out var sentTicks))
                {
                    _rttMs = (Stopwatch.GetTimestamp() - sentTicks) * SkillSpec.MsPerSecond / Stopwatch.Frequency;
                }

                break;
        }
    }

    public void OnLinkClosed(string reason) => _hud.ShowDisconnected(reason);

    private void OnEnterZone(Int64 playerId, UInt32 zoneId)
    {
        if (!ZoneLayout.IsValid(zoneId))
        {
            _hud.AddSystemLine($"모르는 존 번호를 받았습니다: {zoneId}");
            return;
        }

        var previous = _zoneId;
        _myId = playerId;
        _zoneId = zoneId;
        _mpOrder.Reset(zoneId);
        // 새 존은 플레이어를 새로 만들어 반사 처치가 꺼져 있다
        _reflectUntil = 0;
        _visitedZoneIds.Add(zoneId);

        if (!_hasEntered)
        {
            // 전제: 서버는 입장 존 한가운데에 세운다(World ZoneLinkRegistry::FindEntryPoint).
            _hasEntered = true;
            (_x, _y) = ZoneLayout.CenterOf(zoneId);
            _mine = new CharacterView(_main.Models.Create(_myClass.Model, CharacterHeight),
                CharacterHeight, MyLabel(), UiKit.Accent, isMine: true);
            _actors.AddChild(_mine);
            _mine.Place(ToWorld(_x, _y));
            _mine.SetHp(_myHp, _myMaxHp);
            _hud.AddSystemLine($"존 {zoneId}에 입장했습니다 ({ZoneLayout.ProcessOf(zoneId)}).");
            _hud.Toast($"존 {zoneId}", ZoneLayout.ProcessOf(zoneId));
            Main.Log($"입장 zone={zoneId} player={playerId}");
        }
        else if (previous != zoneId)
        {
            _handoffs++;
            var isCrossProcess = ZoneLayout.ProcessOf(previous) != ZoneLayout.ProcessOf(zoneId);
            var route = isCrossProcess ? "다른 ZoneServer 프로세스로 핸드오프" : "같은 ZoneServer 안에서 이동";
            _hud.AddSystemLine($"존 {previous} → 존 {zoneId}: {route}");
            _hud.Toast($"존 {zoneId}", route);
            Main.Log($"존 이동 {previous}->{zoneId} crossProcess={isCrossProcess}");
        }

        // 전제: 입장 통지 뒤에 새 존이 둘레 전원을 출현 통지로 다시 보낸다. 여기서 지우면 경계마다 깜빡이므로
        // 표시만 하고 ViewRefreshGrace 안에 다시 오지 않은 것만 지운다.
        _unconfirmedIds.Clear();
        _unconfirmedIds.UnionWith(_others.Keys);
        _unconfirmedIds.UnionWith(_loots.Keys);
        _unconfirmedUntil = Now + ViewRefreshGrace;
        _pickupSentTimes.Clear();
        foreach (var other in _others.Values)
        {
            other.SetZone(ZoneLayout.ZoneIdOf(other.X, other.Y), _zoneId);
        }

        // 새 존은 내 좌표를 모른다: 바로 알려 그 존 사람들 화면에 내가 나타나게 한다.
        _isMoveDirty = true;
        _moveSentAt = LongAgoSeconds;
    }

    private void OnMoveNotify(Int64 mover, float x, float y)
    {
        if (mover == _myId)
        {
            (_serverX, _serverY) = (x, y);
            return;
        }

        // 모르는 유닛의 이동은 버린다: 누가 보이는지는 출현·사라짐 통지가 정한다.
        if (_others.TryGetValue(mover, out var other))
        {
            other.X = x;
            other.Y = y;
            other.View.MoveTo(ToWorld(x, y));
            other.SetZone(ZoneLayout.ZoneIdOf(x, y), _zoneId);
        }
    }

    // 송신 간격을 기다리지 않는다: 기다리는 동안 걸은 거리만큼 보정 좌표에서 멀어져 서버가 보정 기다림을 끝내지 않는다.
    private void SendCorrectedMove(PacketId id, Byte[] bodyBytes)
    {
        if (_main.Link is { IsConnected: true } link)
        {
            link.Send(id, bodyBytes);
            _hud.CountSent();
        }
    }

    // 서버가 내 이동을 거절했다: 서버가 받아들인 마지막 요청 좌표로 바로 옮긴다(보간 없음). 그 좌표는 SendCorrectedMove 가 이미 보냈다.
    private void OnMoveCorrect(float x, float y)
    {
        (_x, _y) = (x, y);
        (_serverX, _serverY) = (x, y);
        _mine?.Place(ToWorld(x, y));
        _isMoveDirty = false;
        _moveSentAt = Now;
        _hud.AddSystemLine($"서버가 이동을 되돌렸습니다 ({x:F1}, {y:F1}).");
    }

    private void OnUnitAppear(Packets.UnitInfo unit)
    {
        if (unit.UnitId == _myId)
        {
            return;
        }

        _unconfirmedIds.Remove(unit.UnitId);

        if (unit.Kind == UnitKind.Loot)
        {
            if (!_loots.ContainsKey(unit.UnitId))
            {
                var type = (UInt16)unit.Variant;
                var view = new LootView(type);
                _actors.AddChild(view);
                view.Position = ToWorld(unit.Position.X, unit.Position.Y);
                _loots[unit.UnitId] = (view, unit.Position.X, unit.Position.Y, type);
                _lootsSeen++;
            }

            return;
        }

        if (!_others.TryGetValue(unit.UnitId, out var other))
        {
            var isMonster = unit.Kind == UnitKind.Monster;
            var look = GameData.Instance.Get<MonsterLook>(unit.Variant) ?? MonsterLook.Unknown(unit.Variant);
            var height = isMonster ? look.Height : CharacterHeight;
            // 플레이어의 variant 는 직업 id. 모르는 직업이면 유닛 id 로 모델을 고른다.
            var playerClass = isMonster ? null : ClassOf(unit.Variant);
            var model = isMonster ? look.Model : playerClass?.Model ?? ModelLibrary.CharacterFor(unit.UnitId);
            Color? personal = isMonster ? null : ModelLibrary.ColorFor(unit.UnitId);
            var view = new CharacterView(_main.Models.Create(model, height), height, string.Empty,
                personal ?? UiKit.Danger, isMine: false, ringColor: personal);
            _actors.AddChild(view);
            view.Place(ToWorld(unit.Position.X, unit.Position.Y));
            other = new Remote(view, unit.Kind,
                isMonster ? look.Name : $"#{unit.UnitId % ShortIdModulo}{ClassTag(playerClass)}");
            _others[unit.UnitId] = other;

            if (isMonster ? _seenMonsterIds.Add(unit.UnitId) : _seenOtherIds.Add(unit.UnitId))
            {
                Main.Log($"{(isMonster ? "몬스터" : "다른 플레이어")} 발견 unit={unit.UnitId} zone={_zoneId}");
            }
        }

        other.X = unit.Position.X;
        other.Y = unit.Position.Y;
        other.View.MoveTo(ToWorld(unit.Position.X, unit.Position.Y));
        // 몬스터는 0 = 표시 안 함
        other.SetLevel(unit.Level);
        other.SetBot(unit.BotKind, unit.BotState);
        NoteBotSeen(unit.UnitId, unit.BotKind);
        other.SetHp(unit.Hp, unit.MaxHp);

        var unitZone = ZoneLayout.ZoneIdOf(unit.Position.X, unit.Position.Y);
        other.SetZone(unitZone, _zoneId);
        if (unitZone != _zoneId && _seenGhostIds.Add(unit.UnitId))
        {
            Main.Log($"경계 너머 유닛 발견 unit={unit.UnitId} zone={unitZone} myZone={_zoneId}");
        }
    }

    private void OnUnitDisappear(Int64 unitId)
    {
        _unconfirmedIds.Remove(unitId);
        if (_others.Remove(unitId, out var other))
        {
            other.View.QueueFree();
        }

        if (_loots.Remove(unitId, out var loot))
        {
            // 누가 주웠는지는 통지에 없다: 줍는 거리 안의 가장 가까운 플레이어로 짐작하고, 없으면 시간이 지난 것으로 본다.
            if (TakerOf(loot.X, loot.Y) is { } taker)
            {
                loot.View.FlyTo(taker, CharacterHeight * LootFlyHeightRatio);
            }
            else
            {
                loot.View.Vanish();
            }

            _pickupSentTimes.Remove(unitId);
        }
    }

    private CharacterView? TakerOf(float x, float y)
    {
        var reach = Pickup.Range + 1f;
        var bestDistance = reach * reach;
        CharacterView? best = null;
        if (_mine is not null && _myHp > 0)
        {
            var distance = ((x - _x) * (x - _x)) + ((y - _y) * (y - _y));
            if (distance <= bestDistance)
            {
                (best, bestDistance) = (_mine, distance);
            }
        }

        foreach (var other in _others.Values)
        {
            if (other.Kind != UnitKind.Player)
            {
                continue;
            }

            var distance = ((x - other.X) * (x - other.X)) + ((y - other.Y) * (y - other.Y));
            if (distance < bestDistance)
            {
                (best, bestDistance) = (other.View, distance);
            }
        }

        return best;
    }

    /// <summary>
    /// 서버가 적용한 태스크를 그대로 덮는다. 요청 번호 0 은 서버가 먼저 한 작업이다: 골드·아이템이면 처치 즉시 지급(Docs/farming.html).
    /// </summary>
    private void OnTaskResult(Int32 errorCode, UInt16 requestPacketId, Packets.TaskRecord[] tasks)
    {
        var isPickup = requestPacketId == (UInt16)PacketId.C2ZPickup;
        var isGranted = requestPacketId == 0;
        if (errorCode != 0)
        {
            if (isPickup)
            {
                _pickupRejectCodes[errorCode] = _pickupRejectCodes.GetValueOrDefault(errorCode) + 1;
            }

            return;
        }

        foreach (var task in tasks)
        {
            // 묶음 삭제(ItemDel)는 팔거나 먹어서 생긴다: 얻은 것이 아니다.
            if (_bag.TryApply(task, out var changed, out var isRemoved))
            {
                if (!isRemoved)
                {
                    OnItemPicked(isPickup, isGranted, changed.TemplateId);
                }

                continue;
            }

            switch (task.Kind)
            {
                case TaskKinds.CurrencyUpdate when TaskKinds.TryReadCurrencyUpdate(task, out var currency,
                    out var before)
                                                   && currency.Type == CurrencyType.Gold:
                    var gained = currency.Amount - before.Amount;
                    _gold = currency.Amount;
                    _hud.SetGold(_gold, gained);
                    if (isGranted)
                    {
                        _grantedGold++;
                    }

                    if (isPickup || isGranted)
                    {
                        _pickedGold += isPickup ? 1 : 0;
                        _hud.AddSystemLine($"골드 +{gained} (합계 {_gold})");
                        _mine?.ShowGain($"+{gained} G", LootView.ColorOf(LootView.Gold));
                        FlyIntoBag(LootView.Gold);
                    }

                    break;

                case TaskKinds.LevelUpdate when TaskKinds.TryReadLevelUpdate(task, out var level,
                    out var previousLevel):
                    OnLevelTask(level, previousLevel);
                    break;

                case TaskKinds.MailAdd when TaskKinds.TryReadMailAdd(task, out var mail, out _):
                    _mails[mail.MailId] = mail;
                    _hud.AddSystemLine($"우편이 왔습니다: {mail.Title} (우편 ID {mail.MailId})");
                    break;

                case TaskKinds.MailDel when TaskKinds.TryReadMailDel(task, out _, out var mail):
                    _mails.Remove(mail.MailId);
                    _hud.AddSystemLine(requestPacketId == 0
                        ? $"우편이 만료되어 사라졌습니다: {mail.Title} (우편 ID {mail.MailId})"
                        : $"우편을 삭제했습니다: {mail.Title} (우편 ID {mail.MailId})");
                    break;
            }
        }

        RefreshInventory();
    }

    /// <summary>존을 옮길 때마다 다시 오므로 통째로 덮는다.</summary>
    private void OnSnapshot(Packets.LevelInfo level, Int64 gold, List<Packets.ItemStack> items, Int32 totalMails,
        List<Packets.MailInfo> mails)
    {
        _myLevel = level;
        _myMaxHp = MaxHpFor(level);
        _myMaxMp = MaxMpFor(level);
        _hud.SetLevel(_myLevel, hasLeveledUp: false);
        if (_mine is not null)
        {
            _mine.DisplayName = MyLabel();
            _mine.SetHp(_myHp, _myMaxHp);
        }

        _gold = gold;
        _hud.SetGold(_gold, 0);
        _bag.Reset(items);

        _mails.Clear();
        foreach (var mail in mails)
        {
            _mails[mail.MailId] = mail;
        }

        _mailsCutAtEnter = Math.Max(0, totalMails - mails.Count);
        RefreshInventory();
        if (!_hasSnapshot)
        {
            _hasSnapshot = true;
            SendTestMails(_main.Options.SendMail);
            if (_main.Options.Open == "bag")
            {
                _hud.ToggleBag();
            }
            else if (_main.Options.Open == "mail")
            {
                _hud.ToggleMail();
            }
        }
        Main.Log($"입장 스냅샷 gold={gold} stacks={items.Count} mails={mails.Count}/{totalMails}");
    }

    private void RefreshInventory()
    {
        var stacks = _bag.Ordered().ToList();
        _hud.SetBag(stacks);
        _hud.SetShopState(_gold, stacks);
        _hud.SetMails([.. _mails.Values.OrderByDescending(mail => mail.MailId)], _mailsCutAtEnter);
    }

    private void FlyIntoBag(UInt16 type)
    {
        if (_mine is null)
        {
            return;
        }

        var head = _mine.GlobalPosition + new Vector3(0, CharacterHeight, 0);
        if (!_camera.IsPositionBehind(head))
        {
            _hud.FlyIntoBag(_camera.UnprojectPosition(head), type);
        }
    }

    /// <summary>확인용(<c>--send-mail=N</c>): 결과는 MailAdd 태스크로 돌아와 우편함에 들어간다.</summary>
    private void SendTestMails(Int32 count)
    {
        if (_main.Link is not { IsConnected: true } link)
        {
            return;
        }

        for (var index = 1; index <= count; index++)
        {
            var title = $"테스트 우편 {index} ({DateTime.Now:HH:mm:ss})";
            link.Send(PacketId.C2ZMailAdd,
                Packets.MailAdd(title, $"{_login.Name}에게 보낸 {index}번째 테스트 우편입니다.\n본문 줄바꿈과 한글이 그대로 오는지 확인합니다.",
                SecondsPerHour * index));
            _hud.CountSent();
        }
    }

    public void DeleteMail(Int64 mailId)
    {
        if (mailId != 0 && _main.Link is { IsConnected: true } link)
        {
            link.Send(PacketId.C2ZMailDel, Packets.MailDel(mailId));
            _hud.CountSent();
        }
    }

    private void OnItemPicked(bool isPickup, bool isGranted, UInt16 type)
    {
        if (!isPickup && !isGranted)
        {
            return;
        }

        _pickedItems += isPickup ? 1 : 0;
        _grantedItems += isGranted ? 1 : 0;
        var total = _bag.CountOf(type);
        _hud.AddSystemLine($"{LootView.NameOf(type)} 획득 (이번 접속 {total}개)");
        _mine?.ShowGain($"+{LootView.NameOf(type)}", LootView.ColorOf(type).Lightened(GainColorLighten));
        FlyIntoBag(type);
    }

    /// <summary>한 명만 받는지는 서버가 정한다: 거절되면 결과로 오고, 주워지면 사라짐 통지가 온다.</summary>
    private void TryPickupNearby(double now)
    {
        if (_myHp <= 0 || _main.Link is not { IsConnected: true } link)
        {
            return;
        }

        // 조금 안쪽에서만 보낸다: 내 좌표가 서버에 닿기 전이면 거리 밖으로 거절된다.
        const float reach = Pickup.Range - 0.5f;
        foreach (var (lootId, loot) in _loots)
        {
            var dx = loot.X - _x;
            var dy = loot.Y - _y;
            if ((dx * dx) + (dy * dy) > reach * reach
                || now - _pickupSentTimes.GetValueOrDefault(lootId, LongAgoSeconds) < PickupRetryInterval)
            {
                continue;
            }

            _pickupSentTimes[lootId] = now;
            link.Send(PacketId.C2ZPickup, Packets.Pickup(lootId));
            _hud.CountSent();
            _pickupsSent++;
        }
    }

    private (float X, float Y)? NearestLoot()
    {
        (float X, float Y)? best = null;
        var bestDistance = LootDetourRange * LootDetourRange;
        foreach (var loot in _loots.Values)
        {
            var distance = ((loot.X - _x) * (loot.X - _x)) + ((loot.Y - _y) * (loot.Y - _y));
            if (distance < bestDistance)
            {
                bestDistance = distance;
                best = (loot.X, loot.Y);
            }
        }

        return best;
    }

    private void OnSkillNotify(Packets.Z2CSkillNotify notify)
    {
        _skillNotifies++;
        var spec = GameData.Instance.Get<SkillSpec>(notify.Skill);
        var isMine = notify.Caster == _myId;
        switch (notify.Phase)
        {
            case SkillPhase.CastStart:
                if (spec is { } cast)
                {
                    _skillEffects.ShowCast(notify.Caster, cast, (notify.CasterAt.X, notify.CasterAt.Y),
                        (notify.AimAt.X, notify.AimAt.Y), notify.DurationMs / SkillSpec.MsPerSecond);
                }

                if (isMine)
                {
                    _cast.OnCastStart(notify.DurationMs, Now);
                    if (!_isTouring && !_main.Options.IsFightEnabled)
                    {
                        _hud.AddSystemLine(
                            $"{spec?.Name ?? $"기술 {notify.Skill}"} 시전 중 " +
                            $"({notify.DurationMs / SkillSpec.MsPerSecond:0.0#}초, 움직이면 취소)");
                    }
                }

                break;

            case SkillPhase.CastCancel:
                _skillEffects.CancelCast(notify.Caster);
                _warnings.OnNotify(notify.Caster, notify.Skill, notify.Target, notify.Phase, notify.DurationMs, Now);
                if (isMine)
                {
                    _cast.OnCastCancel();
                    _myCastsCanceled++;
                    if (!_isTouring && !_main.Options.IsFightEnabled)
                    {
                        _hud.AddSystemLine($"{spec?.Name ?? $"기술 {notify.Skill}"} 시전이 취소되었습니다.");
                    }
                }

                return;

            case SkillPhase.Launch:
                var from = ViewOf(notify.Caster)?.Position ?? ToWorld(notify.CasterAt.X, notify.CasterAt.Y);
                var target = notify.Target;
                _skillEffects.ShowProjectile(from, ToWorld(notify.AimAt.X, notify.AimAt.Y),
                    () => ViewOf(target)?.Position, notify.DurationMs / SkillSpec.MsPerSecond);
                break;

            case SkillPhase.EffectStart:
                // 예고·투사체가 없어 화면 동기 측정에서 뺀다(return).
                if (isMine)
                {
                    if (_selfSkill.OnEffectStart(notify.Skill, Now) is { } confirmed)
                    {
                        // 쿨다운은 받은 시각부터: 서버보다 먼저 끝나지 않게
                        _skillReadyTimes[confirmed.Slot] = confirmed.ReadyAt;
                    }

                    _reflectUntil = Now + (notify.DurationMs / SkillSpec.MsPerSecond);
                    _hud.AddSystemLine(
                        $"{spec?.Name ?? $"기술 {notify.Skill}"} 켜짐 " +
                        $"({notify.DurationMs / SkillSpec.MsPerSecond:0.#}초 동안 나를 때린 몬스터는 바로 쓰러집니다)");
                    RefreshReflectLabel();
                }

                return;
        }

        if (!isMine)
        {
            _warnings.OnNotify(notify.Caster, notify.Skill, notify.Target, notify.Phase, notify.DurationMs, Now);
        }
    }

    // 회피 예측: 보내는 즉시 도착 자리로 옮긴다. 아직 안 보낸 걸음을 먼저 보내 서버가 회피 거리를 지금 자리에서 재게 한다.
    // 서버가 거절하면 Z2CMoveCorrect 가 평소처럼 되돌린다.
    private void TryDodge(Vector2 direction)
    {
        if (_myHp <= 0 || direction == Vector2.Zero || Now < _dodgeReadyAt
            || _main.Link is not { IsConnected: true } link)
        {
            return;
        }

        if (_isMoveDirty)
        {
            link.Send(PacketId.C2ZMove, Packets.Move(_x, _y));
        }

        const float edge = 0.01f;
        var step = direction.Normalized() * (Packets.DodgeDistance - DodgeDistanceMargin);
        var to = (X: Math.Clamp(_x + step.X, edge, ZoneLayout.WorldMaxX - edge),
            Y: Math.Clamp(_y + step.Y, edge, ZoneLayout.WorldMaxY - edge));
        link.Send(PacketId.C2ZDodge, new Packets.C2ZDodge(new Packets.Position(to.X, to.Y)).ToBytes());
        _hud.CountSent();

        (_x, _y) = to;
        _isMoveDirty = false;
        _moveSentAt = Now;
        _steppedAt = Now;
        _dodgeReadyAt = Now + DodgeCooldownSeconds;
        _dodgeLockUntil = Now + DodgeLockSeconds;
        _dodgeInvulnUntil = Now + (Packets.DodgeInvulnMs / SkillSpec.MsPerSecond);
        _dodges++;
        _mine?.Dodge(ToWorld(to.X, to.Y), isBlink: _myClass.Key == "mage");
    }

    // WASD 두 번 = 그 방향으로 회피(샌드박스와 같은 조작).
    private bool TryDoubleTapDodge(Key key)
    {
        Vector2? screen = key switch
        {
            Key.W or Key.Up => new Vector2(0, 1),
            Key.S or Key.Down => new Vector2(0, -1),
            Key.A or Key.Left => new Vector2(-1, 0),
            Key.D or Key.Right => new Vector2(1, 0),
            _ => null,
        };
        if (screen is not { } pressed)
        {
            return false;
        }

        var isDoubleTap = key == _lastTapKey && Now - _lastTapAt <= DoubleTapSeconds;
        (_lastTapKey, _lastTapAt) = isDoubleTap ? (Key.None, LongAgoSeconds) : (key, Now);
        if (isDoubleTap)
        {
            TryDodge(ScreenToGround(pressed));
        }

        return isDoubleTap;
    }

    private Vector2 LastMoveDirection()
    {
        var input = Vector2.Zero;
        if (Input.IsPhysicalKeyPressed(Key.A) || Input.IsPhysicalKeyPressed(Key.Left)) input.X -= 1;
        if (Input.IsPhysicalKeyPressed(Key.D) || Input.IsPhysicalKeyPressed(Key.Right)) input.X += 1;
        if (Input.IsPhysicalKeyPressed(Key.W) || Input.IsPhysicalKeyPressed(Key.Up)) input.Y += 1;
        if (Input.IsPhysicalKeyPressed(Key.S) || Input.IsPhysicalKeyPressed(Key.Down)) input.Y -= 1;
        return input == Vector2.Zero ? ScreenToGround(new Vector2(0, 1)) : ScreenToGround(input);
    }

    // 서버는 이미 그 자리로 옮겼다(뒤따르는 이동 알림도 같은 자리). 걸어가지 않고 빠르게 미끄러지게만 그린다.
    private void OnKnockBack(Int64 target, float x, float y)
    {
        if (target == _myId)
        {
            // 서버는 이 좌표를 되보낼 때까지 그 전에 보낸 내 이동을 버린다(EMoveReject.Knocked). 바로 되보낸다.
            (_x, _y) = (x, y);
            (_serverX, _serverY) = (x, y);
            SendCorrectedMove(PacketId.C2ZMove, Packets.Move(x, y));
            _isMoveDirty = false;
            _moveSentAt = Now;
            _dodgeLockUntil = Math.Max(_dodgeLockUntil, Now + KnockDodgeLockSeconds);
            _knockedMe++;
        }

        if (ViewOf(target) is { } view)
        {
            view.KnockTo(ToWorld(x, y));
            _knockbacks++;
        }
    }

    private void OnAttack(Int64 attacker, Int64 target, Int32 damage, Int32 targetHp, Byte skill,
                          ((float X, float Y) From, (float X, float Y) To)? server, UInt32 notifyZoneId)
    {
        if (attacker != _myId)
        {
            _othersAttacks++;
            if (_warnings.OnResult(attacker, skill, target, Now) is { } lead)
            {
                _warnedAttacks++;
                _leadSumMs += lead * MsPerSecond;
            }
        }

        var attackerView = ViewOf(attacker);
        var targetView = ViewOf(target);
        if (attackerView is not null)
        {
            if (targetView is not null)
            {
                attackerView.FaceTowards(targetView.Position);
            }

            if (attacker != _myId || !_prediction.OnResult(skill, Now))
            {
                attackerView.PlayAttack();
            }
        }

        targetView?.PlayHit(damage, isMine: target == _myId);
        if (target == _myId && damage == 0 && Now < _dodgeInvulnUntil + DodgedHitGraceSeconds && Now >= _reflectUntil)
        {
            _dodgedHits++;
        }

        var skillSpec = GameData.Instance.Get<SkillSpec>(skill);
        // 반사 처치(자기 기술)는 몰이 사냥에서 한꺼번에 많이 나서 불꽃·멈춤 없이 숫자만 띄운다. 0 피해(막음)도 같다.
        if (targetView is not null && damage > 0 && skillSpec is not { IsSelf: true })
        {
            _hitFeel.OnHit(targetView.Position, attackerView?.Position, isByMe: attacker == _myId,
                isOnMe: target == _myId,
                isKilled: targetHp == 0);
        }
        _combat.ShowAttack(attackerView?.Position, targetView?.Position, server, skillSpec?.IsProjectile ?? false);

        if (attacker == _myId)
        {
            _hits++;
            if (targetHp == 0)
            {
                _kills++;
                _reflectKills += skillSpec is { IsSelf: true } ? 1 : 0;
                Main.Log($"처치 unit={target}");
            }

            var isAcross = server is { } judgedAt
                && ZoneLayout.ZoneIdOf(judgedAt.To.X, judgedAt.To.Y)
                    != ZoneLayout.ZoneIdOf(judgedAt.From.X, judgedAt.From.Y);
            if (isAcross)
            {
                _hitsAcross++;
            }

            // 자동 순회 중엔 줄이 너무 많아 알리지 않는다.
            if (!_isTouring)
            {
                var who = _others.GetValueOrDefault(target) is { Kind: UnitKind.Player } ? "플레이어" : "몬스터";
                var judged = string.Empty;
                // 반사 처치는 사거리가 없다
                if (server is { } s && skillSpec is not { IsSelf: true })
                {
                    var distance = MathF.Sqrt(((s.To.X - s.From.X) * (s.To.X - s.From.X))
                            + ((s.To.Y - s.From.Y) * (s.To.Y - s.From.Y)));
                    var range = skillSpec?.Range ?? 0f;
                    judged = isAcross
                        ? $" · 서버 판정 거리 {distance:F1} (사거리 {range:0.#} + 경계 여유 {Skills.GhostRangeSlack:F0}, 존 " +
                        $"{ZoneLayout.ZoneIdOf(s.To.X, s.To.Y)})"
                        : $" · 서버 판정 거리 {distance:F1} (사거리 {range:0.#})";
                }

                var name = skillSpec?.Name ?? "공격";
                _hud.AddSystemLine(targetHp == 0 ? $"{name}: {who}에게 {damage} 피해, 쓰러뜨렸습니다.{judged}"
                        : $"{name}: {who}에게 {damage} 피해 (남은 HP {targetHp}){judged}");
            }
        }
        // 옛 존 피격은 새 존 입장 HP 보다 늦게 닿을 수 있다(OnHpNotify 와 같은 거르기). 거른 통지는 HUD 줄·쓰러짐 집계에도 쓰지 않는다.
        var isMine = target == _myId;
        var isOwnAccepted = isMine && OwnHpFilter.ShouldAccept(notifyZoneId, _zoneId);
        // 반사로 막은 타격(0)은 처치 줄이 따로 나온다
        if (attacker != _myId && isOwnAccepted && !(damage == 0 && Now < _reflectUntil))
        {
            _hud.AddSystemLine($"{damage} 피해를 받았습니다 (HP {targetHp})");
        }

        if (isOwnAccepted)
        {
            _myHp = targetHp;
            _mine!.DisplayName = MyLabel();
            _mine.SetHp(_myHp, _myMaxHp);

            if (targetHp == 0)
            {
                _deaths++;
                _hud.AddSystemLine("쓰러졌습니다. 잠시 뒤 그 자리에서 일어납니다.");
            }
        }
        else if (!isMine && _others.TryGetValue(target, out var other))
        {
            other.SetHp(targetHp, other.MaxHp);
        }
    }

    private void OnRespawn(Int64 unitId, float x, float y, Int32 hp)
    {
        if (unitId == _myId)
        {
            // 쓰러지기 직전 보낸 이동은 서버가 지웠을 수 있다: 서버는 다음 이동을 이 좌표에서 잰다.
            (_x, _y) = (x, y);
            (_serverX, _serverY) = (x, y);
            _mine?.Place(ToWorld(x, y));
            _myHp = hp;
            _mine!.DisplayName = MyLabel();
            _mine.SetHp(_myHp, _myMaxHp);
            return;
        }

        if (_others.TryGetValue(unitId, out var other))
        {
            other.X = x;
            other.Y = y;
            other.View.Place(ToWorld(x, y));
            other.SetHp(hp, other.MaxHp);
        }
    }

    private CharacterView? ViewOf(Int64 unitId) => unitId == _myId ? _mine : _others.GetValueOrDefault(unitId)?.View;

    private string MyLabel() => $"{_login.Name}{ClassTag(_myClass)}{LevelTag(_myLevel.Level)}  HP " +
        $"{_myHp}{(_myMaxMp > 0 ? $"  MP {_myMp}" : string.Empty)}{ReflectTag()}";

    private static string LevelTag(Byte level) => level > 0 ? $" Lv {level}" : string.Empty;

    // 서버 LevelSpec::ScaleMp 와 같은 셈이어야 한다(직업 MP 0 이면 0, 아니면 버림·1 이상). 입장·레벨 업 뒤 Z2CMpNotify 가 서버 값으로 덮는다.
    private Int32 MaxMpFor(Packets.LevelInfo level)
    {
        var levels = GameData.Levels;
        var spec = levels.Rows.TryGetValue(level.Level, out var row) ? row : levels.All[^1];
        return _myClass.MaxMp <= 0 ? 0
            : Math.Max(1, (Int32)((Int64)_myClass.MaxMp * spec.MpPct / LevelTable.HundredPercent));
    }

    // 서버 LevelSpec::ScaleHp 와 같은 셈이어야 한다(버림, 1 이상).
    private Int32 MaxHpFor(Packets.LevelInfo level)
    {
        var levels = GameData.Levels;
        var spec = levels.Rows.TryGetValue(level.Level, out var row) ? row : levels.All[^1];
        return Math.Max(1, (Int32)((Int64)_myClass.MaxHp * spec.HpPct / LevelTable.HundredPercent));
    }

    /// <summary>
    /// 숫자만 덮는다. 레벨 업 표시(최대 HP·이름표·알림)는 뒤에 오는 <see cref="PacketId.Z2CLevelUpNotify"/>가 한다:
    /// 태스크는 숫자의 정답, 통지는 둘레 표시용.
    /// </summary>
    private void OnLevelTask(Packets.LevelInfo level, Packets.LevelInfo previous)
    {
        var gained = GameData.Levels.TotalExp(level) - GameData.Levels.TotalExp(previous);
        _expGained += Math.Max(0, gained);
        _myLevel = level;
        _hud.SetLevel(_myLevel, hasLeveledUp: level.Level > previous.Level);
        if (gained > 0)
        {
            _mine?.ShowGain($"+{gained} EXP", new Color("#9fd4ff"));
        }
    }

    private void OnLevelUp(Int64 unitId, Byte level, Int32 hp, Int32 maxHp)
    {
        if (unitId == _myId)
        {
            _levelUps++;
            _myLevel = _myLevel with { Level = level };
            (_myHp, _myMaxHp) = (hp, maxHp);
            _mine!.DisplayName = MyLabel();
            _mine.SetHp(_myHp, _myMaxHp);
            _mine.ShowGain($"LEVEL UP!  Lv {level}", UiKit.Accent);
            _hud.SetLevel(_myLevel, hasLeveledUp: true);
            _hud.Toast("레벨 업!", $"Lv {level}  ·  최대 HP {maxHp}");
            _hud.AddSystemLine($"레벨이 올랐습니다: Lv {level} (최대 HP {maxHp})");
            Main.Log($"레벨 업 level={level} maxHp={maxHp}");
            return;
        }

        if (_others.TryGetValue(unitId, out var other))
        {
            other.SetLevel(level);
            other.SetHp(hp, maxHp);
            if (other.Kind == UnitKind.Player && !_isTouring)
            {
                _hud.AddSystemLine($"#{unitId % ShortIdModulo} 이(가) Lv {level} 이 되었습니다");
            }
        }
    }

    private string ReflectTag() => ReflectSecondsLeft() is > 0 and var left ? $"  [반사 {left}]" : string.Empty;

    private Int32 ReflectSecondsLeft() => (Int32)Math.Ceiling(Math.Max(0, _reflectUntil - Now));

    // 남은 초가 바뀔 때만 다시 쓴다: 프레임마다 글자를 바꾸지 않게.
    private void RefreshReflectLabel()
    {
        var left = ReflectSecondsLeft();
        if (left != _reflectShownSeconds && _mine is not null)
        {
            _reflectShownSeconds = left;
            _mine.DisplayName = MyLabel();
        }
    }

    private static ClassSpec? ClassOf(Byte classId) => GameData.Instance.Get<ClassSpec>(classId);

    private static string ClassTag(ClassSpec? spec) => spec is { } known ? $" [{known.Name}]" : string.Empty;

    private string SkillKeys() =>
        string.Join(" · ", _myClass.Skills.Select((skill, index) => $"{index + 1} {skill.Name}"));

    /// <summary>
    /// 판정은 서버가 한다: 여기서 거르는 것은 보내 봐야 거절될 것(사거리 밖·쿨다운·시전 중)뿐이다.
    /// <paramref name="slot"/>이 없으면(자동 공격) 뒤 칸(큰 기술)부터 고른다.
    /// </summary>
    private void TryAttackNearest(Int32? slot = null)
    {
        if (_myHp <= 0 || _main.Link is not { IsConnected: true } link)
        {
            return;
        }

        var isManual = slot is not null;
        if (slot is { } pressed && pressed >= _myClass.Skills.Count)
        {
            _hud.AddSystemLine($"{_myClass.Name}의 기술은 {SkillKeys()}입니다.");
            return;
        }

        if (slot is { } self && _myClass.Skills[self].IsSelf)
        {
            TryUseSelfSkill(self, isManual: true);
            return;
        }

        if (_cast.IsCasting(Now))
        {
            if (isManual)
            {
                _hud.AddSystemLine($"시전 중입니다 ({_cast.Until - Now:F1}초).");
            }

            return;
        }

        // 다른 존 대상은 서버가 사거리에 여유를 더하므로 여기서도 더한다(Docs/zone-boundary-combat.html).
        // 가장 가까운 하나만 보면 안 된다: 그것이 사거리 밖일 때 조금 더 멀지만 여유 덕에 닿는 다른 존 대상을 놓친다.
        var candidates = _others
            .Where(pair => pair.Value.Hp > 0
                && (pair.Value.Kind == UnitKind.Monster || (_isPvpOn && pair.Value.Kind == UnitKind.Player)))
            .Select(pair => (pair.Key, pair.Value.Kind,
                Distance: MathF.Sqrt(((pair.Value.X - _x) * (pair.Value.X - _x))
                    + ((pair.Value.Y - _y) * (pair.Value.Y - _y))),
                Slack: ZoneLayout.ZoneIdOf(pair.Value.X, pair.Value.Y) == _zoneId ? 0f : Skills.GhostRangeSlack))
            .OrderBy(candidate => candidate.Distance)
            .ToList();
        var nearest = candidates.FirstOrDefault();
        if (nearest.Key == 0)
        {
            if (isManual)
            {
                _hud.AddSystemLine(_isPvpOn ? "보이는 대상이 없습니다." : "보이는 몬스터가 없습니다. (P: 플레이어도 대상에)");
            }

            return;
        }

        // 걷는 중엔 시전 없는 기술만: 걸으면 서버가 시전을 취소한다. 막 멈춘 직후도 걷는 것으로 본다(마지막 이동이 다음 서버 틱에 들어간다).
        var isWalking =
            _isTouring || (_main.Options.Goto is not null && !_hasReachedGoto)
            || Now - _steppedAt < StandStillBeforeCast;
        Int32[] skillIndices = slot is { } only
            ? [only]
            : [.. Enumerable.Range(0, _myClass.Skills.Count).Reverse()
                .Where(index => !_myClass.Skills[index].IsSelf && (!isWalking || _myClass.Skills[index].CastMs == 0))];
        foreach (var index in skillIndices)
        {
            var skill = _myClass.Skills[index];
            var target = candidates.FirstOrDefault(candidate => candidate.Distance <= skill.Range + candidate.Slack);
            if (target.Key == 0)
            {
                if (isManual)
                {
                    var what = nearest.Kind == UnitKind.Player ? "플레이어" : "몬스터";
                    var slack = nearest.Slack > 0 ? $" + 경계 여유 {nearest.Slack:F0}" : string.Empty;
                    _hud.AddSystemLine(
                        $"{skill.Name} 사거리({skill.Range:0.#}{slack}) 밖입니다. 가장 가까운 {what}까지 {nearest.Distance:F1}");
                }

                continue;
            }

            if (Now < _skillReadyTimes[index])
            {
                if (isManual)
                {
                    _hud.AddSystemLine($"{skill.Name} 재사용 대기 중 ({_skillReadyTimes[index] - Now:F1}초)");
                }

                continue;
            }

            if (!HasMpFor(skill, isManual))
            {
                continue;
            }

            link.Send(PacketId.C2ZAttack, Packets.Attack(skill.NeedsTarget ? target.Key : 0, skill.Id));
            _hud.CountSent();
            // 시전 기술은 서버의 시전 시작 통지가 동작을 정하므로 예측하지 않는다.
            if (skill.CastMs == 0 && _mine is not null)
            {
                if (ViewOf(target.Key) is { } targetView)
                {
                    _mine.FaceTowards(targetView.Position);
                }

                _mine.PlayAttack();
                _prediction.OnSent(skill.Id, Now);
            }

            _skillReadyTimes[index] = AttackCooldown.OnSent(Now, skill.Cooldown);
            // 시전 통지가 오기 전에도 다른 기술을 보내지 않게 미리 막는다(통지가 오면 그 값으로 맞추고, 거절되면 푼다).
            _cast.OnSent(skill, Now);
            _attacksSent++;
            return;
        }
    }

    /// <summary>결과는 EffectStart 통지로 온다.</summary>
    private void TryUseSelfSkill(Int32 index, bool isManual)
    {
        if (_myHp <= 0 || _main.Link is not { IsConnected: true } link)
        {
            return;
        }

        var skill = _myClass.Skills[index];
        if (!SelfSkillCooldown.CanSend(_cast.IsCasting(Now), Now, _skillReadyTimes[index]))
        {
            if (isManual)
            {
                _hud.AddSystemLine(_cast.IsCasting(Now)
                    ? $"시전 중입니다 ({_cast.Until - Now:F1}초)."
                    : $"{skill.Name} 재사용 대기 중 ({_skillReadyTimes[index] - Now:F1}초)");
            }

            return;
        }

        if (!HasMpFor(skill, isManual))
        {
            return;
        }

        link.Send(PacketId.C2ZAttack, Packets.Attack(0, skill.Id));
        _hud.CountSent();
        // 미리 쿨다운을 건다. 서버가 거절하면(Z2CAttackRejected) 보내기 전 값으로 되돌린다.
        _skillReadyTimes[index] = _selfSkill.OnSent(skill.Id, index, _skillReadyTimes[index], Now, skill.Cooldown);
        _attacksSent++;
    }

    private void TryAutoReflect()
    {
        var index =
            _myClass.Skills.Select((skill, slot) => skill.IsSelf ? slot : -1).FirstOrDefault(slot => slot >= 0, -1);
        if (index < 0 || Now < _reflectUntil || Now < _skillReadyTimes[index])
        {
            return;
        }

        var hasNearMonster = _others.Values.Any(other => other.Kind == UnitKind.Monster && other.Hp > 0
            && ((other.X - _x) * (other.X - _x)) + ((other.Y - _y) * (other.Y - _y)) <= ReflectNear * ReflectNear);
        if (hasNearMonster)
        {
            TryUseSelfSkill(index, isManual: false);
        }
    }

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
            _hud.CountSent();
            _moveSentAt = now;
            _isMoveDirty = false;
        }

        if (now - _pingSentAt >= PingInterval)
        {
            link.Send(PacketId.C2ZEcho, Packets.Echo(Stopwatch.GetTimestamp()));
            _hud.CountSent();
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
            TryAttackNearest();
        }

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

    public override void _UnhandledInput(InputEvent @event)
    {
        if (@event is InputEventMouseButton { Pressed: true } wheel)
        {
            if (wheel.ButtonIndex == MouseButton.WheelUp)
            {
                Zoom = Mathf.Clamp(Zoom - ZoomStep, MinZoom, MaxZoom);
            }
            else if (wheel.ButtonIndex == MouseButton.WheelDown)
            {
                Zoom = Mathf.Clamp(Zoom + ZoomStep, MinZoom, MaxZoom);
            }
        }

        // 누름 상태는 이벤트의 버튼 마스크로 본다: 놓기가 UI 에 먹혀도 회전이 붙어 남지 않게.
        if (@event is InputEventMouseMotion drag && (drag.ButtonMask & MouseButtonMask.Right) != 0)
        {
            _cameraYaw = Mathf.Wrap(_cameraYaw - (drag.Relative.X * CameraTurnPerPixel), -Mathf.Pi, Mathf.Pi);
        }

        if (@event is InputEventMouseButton { Pressed: true, ButtonIndex: MouseButton.Left } click
            && !TryClickNpc(click.Position))
        {
            SelectBotAt(click.Position);
        }

        if (@event is not InputEventKey { Pressed: true, Echo: false } key || UiKit.IsTyping(GetViewport()))
        {
            return;
        }

        if (TryDoubleTapDodge(key.PhysicalKeycode))
        {
            return;
        }

        switch (key.PhysicalKeycode)
        {
            case Key.Space:
                TryDodge(LastMoveDirection());
                break;
            case Key.Enter or Key.KpEnter:
                _hud.FocusChat();
                GetViewport().SetInputAsHandled();
                break;
            case Key.Key1:
                TryAttackNearest(0);
                break;
            case Key.Key2:
                TryAttackNearest(1);
                break;
            case Key.Key3:
                TryAttackNearest(2);
                break;
            case Key.Key4:
                TryAttackNearest(Key4SkillSlot);
                break;
            case Key.Key5:
                UsePotion(isMpPotion: false);
                break;
            case Key.Key6:
                UsePotion(isMpPotion: true);
                break;
            case Key.I:
                _hud.ToggleBag();
                break;
            case Key.M:
                _hud.ToggleMail();
                break;
            case Key.Escape:
                _hud.CloseWindows();
                break;
            case Key.H:
                _hitFeel.IsHitStopOn = !_hitFeel.IsHitStopOn;
                _hud.AddSystemLine(_hitFeel.IsHitStopOn ? "히트스톱을 켰습니다(내가 때리거나 맞으면 잠깐 멈칫). (H로 끄기)" : "히트스톱을 껐습니다.");
                break;
            case Key.K:
                _hitFeel.IsShakeOn = !_hitFeel.IsShakeOn;
                _hud.AddSystemLine(_hitFeel.IsShakeOn ? "화면 흔들림을 켰습니다. (K로 끄기)" : "화면 흔들림을 껐습니다.");
                break;
            case Key.F2:
                _isTouring = !_isTouring;
                _hud.AddSystemLine(_isTouring ? $"자동 순회를 켰습니다. 존 {string.Join("→", TourZones())}을 돕니다. (F2로 끄기)"
                        : "자동 순회를 껐습니다.");
                break;
            case Key.F3:
                _aoi.Visible = !_aoi.Visible;
                _hud.AddSystemLine(_aoi.Visible
                    ? "시야 격자를 켰습니다. 빨강 내 칸, 노랑 Near(틱마다·전투까지), 파랑 Far(위치 200ms마다·죽음·부활만). 카메라가 5x5가 보이게 멀어집니다."
                    : "시야 격자를 껐습니다. 카메라가 가까이 돌아옵니다.");
                break;
            case Key.F4:
                _combat.Visible = !_combat.Visible;
                _hud.AddSystemLine(_combat.Visible
                    ? "전투 표시를 켰습니다. 주황·하늘 원 = 기본 공격(근거리·원거리) 사거리, 흰 선 = 화면 위치, 초록 = 서버가 판정한 위치, 빨강 X = 거절."
                    : "전투 표시를 껐습니다.");
                break;
            case Key.F5:
                if (key.ShiftPressed)
                {
                    ClearWaypoints();
                }
                else
                {
                    AddWaypointHere();
                }

                break;
            case Key.F6:
                StartOffline();
                break;
            case Key.F7:
                _isBotPanelOn = !_isBotPanelOn;
                _hud.AddSystemLine(_isBotPanelOn
                    ? "봇 패널을 켰습니다. 고른 봇(클릭), 없으면 가장 가까운 봇의 행동 트리 가지를 보여 줍니다."
                    : "봇 패널을 껐습니다.");
                break;
            case Key.F:
                InteractShop();
                break;
            case Key.P:
                _isPvpOn = !_isPvpOn;
                _hud.AddSystemLine(_isPvpOn ? "PvP를 켰습니다. 1·2가 가장 가까운 플레이어도 때립니다(경계 너머 포함). (P로 끄기)"
                        : "PvP를 껐습니다. 몬스터만 때립니다.");
                break;
        }
    }

    public void SendChat(string text)
    {
        if (text.Trim().Length > 0 && _main.Link is { IsConnected: true } link)
        {
            link.Send(PacketId.C2ZChat, Packets.Chat(text.Trim()));
            _hud.CountSent();
        }
    }

    public void ReturnToLogin() => _main.ShowLogin(string.Empty);

    private static IEnumerable<UInt32> TourZones() =>
        ZoneLayout.Ids.OrderBy(zone => ZoneLayout.CellOf(zone).Row)
            .ThenBy(zone => ZoneLayout.CellOf(zone).Row % 2 == 0 ? ZoneLayout.CellOf(zone).Column
                : -ZoneLayout.CellOf(zone).Column);

    private void MoveLocal(float dt)
    {
        dt = MoveCorrection.ClampStepSeconds(dt);
        var direction = Vector2.Zero;
        if (_myHp <= 0)
        {
            // 쓰러진 동안은 서버도 이동을 받지 않는다
            return;
        }

        if (Now < _dodgeLockUntil)
        {
            // 구르는 중·밀린 직후: 서버가 정한 자리에서 다시 걷는다
            return;
        }

        if (OfflineDemoDirection() is { } demo)
        {
            direction = demo;
        }
        else if (ShopWalkDirection() is { } toShop)
        {
            direction = toShop;
        }
        else if (_isTouring)
        {
            // 룻 바로 위에 서면 멈춰서 줍기 결과를 기다린다.
            if (NearestLoot() is { } loot)
            {
                var toLoot = new Vector2(loot.X - _x, loot.Y - _y);
                direction = toLoot.Length() > 1f ? toLoot.Normalized() : Vector2.Zero;
            }
            else
            {
                var (tx, ty) = _tourPoints[_tourIndex];
                var toPoint = new Vector2(tx - _x, ty - _y);
                if (toPoint.Length() < 2f)
                {
                    _tourIndex = (_tourIndex + 1) % _tourPoints.Length;
                }

                direction = toPoint.Normalized();
            }
        }
        else if (_main.Options.Goto is { } point && !_hasReachedGoto)
        {
            // --goto: 도착한 뒤에는 손으로 움직일 수 있다.
            var toPoint = new Vector2(point.X - _x, point.Y - _y);
            if (toPoint.Length() <= _myClass.MoveSpeed * dt)
            {
                // 딱 맞춰 선다: 넘어가 되돌아오며 떨지 않게
                (_x, _y) = point;
                _isMoveDirty = true;
                _steppedAt = Now;
                _hasReachedGoto = true;
                return;
            }

            direction = toPoint;
        }
        else if (!UiKit.IsTyping(GetViewport()))
        {
            if (Input.IsPhysicalKeyPressed(Key.A) || Input.IsPhysicalKeyPressed(Key.Left)) direction.X -= 1;
            if (Input.IsPhysicalKeyPressed(Key.D) || Input.IsPhysicalKeyPressed(Key.Right)) direction.X += 1;
            if (Input.IsPhysicalKeyPressed(Key.W) || Input.IsPhysicalKeyPressed(Key.Up)) direction.Y += 1;
            if (Input.IsPhysicalKeyPressed(Key.S) || Input.IsPhysicalKeyPressed(Key.Down)) direction.Y -= 1;
            direction = ScreenToGround(direction);
        }

        if (direction == Vector2.Zero)
        {
            return;
        }

        direction = direction.Normalized() * _myClass.MoveSpeed * dt;
        // 월드 밖 좌표는 맡는 존이 없어 서버가 이동을 처리할 곳을 못 찾는다.
        const float edge = 0.01f;
        _x = Math.Clamp(_x + direction.X, edge, ZoneLayout.WorldMaxX - edge);
        _y = Math.Clamp(_y + direction.Y, edge, ZoneLayout.WorldMaxY - edge);
        _isMoveDirty = true;
        _steppedAt = Now;
    }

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
        $"reflectKills={_reflectKills} knockbacks={_knockbacks} knockedMe={_knockedMe} dodges={_dodges} " +
        $"dodgedHits={_dodgedHits} gold={_gold} " +
        $"bag={_bag.Describe()} " +
        $"pickupRejected={string.Join(",", _pickupRejectCodes.Select(pair => $"{pair.Key}:{pair.Value}"))} " +
        $"skillNotifies={_skillNotifies} myCastsCanceled={_myCastsCanceled} othersAttacks={_othersAttacks} " +
        $"warned={_warnedAttacks} " +
        $"leadMs={(_warnedAttacks > 0 ? _leadSumMs / _warnedAttacks : 0):F0} {_prediction.Describe()} {BotSummary()} " +
        $"{ShopSummary()}";

    // 요약 줄의 이름이라 바꾸지 않는다(CLAUDE.md 클라이언트 자동 확인의 rejected=이유:수).
    private static string RejectName(Byte reason) => reason switch
    {
        (Byte)AttackReject.UnknownSkill => "skill",
        (Byte)AttackReject.AttackerDead => "attackerDead",
        (Byte)AttackReject.NoTarget => "noTarget",
        (Byte)AttackReject.TargetDead => "targetDead",
        (Byte)AttackReject.OutOfRange => "range",
        (Byte)AttackReject.Cooldown => "cooldown",
        (Byte)AttackReject.Casting => "casting",
        (Byte)AttackReject.NotEnoughMp => "mp",
        _ => $"#{reason}",
    };

    /// <summary>서버 y 가 클수록 화면 안쪽(-Z)이다.</summary>
    public static Vector3 ToWorld(float x, float y) => new(x * WorldScale, 0, -y * WorldScale);

    // ---- 바닥 ----

    // 바닥(존 판·이름)·경계선·울타리, 미터. 바깥 바닥은 월드보다 넓게 깔아 끝이 보이지 않게 한다.
    private const Int32 OuterGroundScale = 4;
    private const float OuterGroundY = -0.02f;
    private const float FloorTextLift = 0.02f;
    private const Int32 ZoneNameFontSize = 140;
    private const float ZoneNameOffsetZ = 3.5f;
    private const Int32 ZoneInfoFontSize = 56;
    private const float ZoneInfoOffsetZ = 6f;
    private const float FloorTextPixelSize = 0.02f;
    private static readonly Color s_floorTextColor = new(1, 1, 1, 0.25f);
    private static readonly Vector3 s_floorTextRotationDegrees = new(-90, 0, 0);
    private const float BorderEmissionEnergy = 0.8f;
    private const float BorderY = 0.01f;
    private const float BorderWidth = 0.25f;
    private const float BorderHeight = 0.04f;
    private const float FenceRoughness = 0.9f;
    private const float FenceY = 0.3f;
    private const float FenceHeight = 0.6f;
    private const float FenceThickness = 0.3f;
    // 큰 나무 간격은 spacing 의 0.7~1.3 배, 울타리에서 3~10 바깥
    private const float TreeSpacingMin = 0.7f;
    private const float TreeSpacingJitter = 0.6f;
    private const float TreeOutwardMin = 3f;
    private const float TreeOutwardJitter = 7f;

    private static void BuildGround(Node3D world, ModelLibrary models)
    {
        var width = ZoneLayout.WorldMaxX * WorldScale;
        var depth = ZoneLayout.WorldMaxY * WorldScale;
        var size = ZoneLayout.ZoneSize * WorldScale;

        world.AddChild(new MeshInstance3D
        {
            Mesh = new PlaneMesh { Size = new Vector2(width * OuterGroundScale, depth * OuterGroundScale) },
            MaterialOverride = new StandardMaterial3D { AlbedoColor = new Color("#2f3b2c"), Roughness = 1 },
            Position = new Vector3(width / 2, OuterGroundY, -depth / 2),
        });

        foreach (var zoneId in ZoneLayout.Ids)
        {
            var (cx, cy) = ZoneLayout.CenterOf(zoneId);
            var center = ToWorld(cx, cy);
            world.AddChild(new MeshInstance3D
            {
                Mesh = new PlaneMesh { Size = new Vector2(size, size) },
                MaterialOverride =
                    new StandardMaterial3D { AlbedoColor = new Color(ZoneLayout.GroundOf(zoneId)), Roughness = 1 },
                Position = center,
            });

            world.AddChild(FloorText(ZoneLayout.NameOf(zoneId), ZoneNameFontSize,
                center + new Vector3(0, FloorTextLift, ZoneNameOffsetZ)));
            world.AddChild(FloorText($"ZONE {zoneId} · {ZoneLayout.ProcessOf(zoneId)}", ZoneInfoFontSize,
                center + new Vector3(0, FloorTextLift, ZoneInfoOffsetZ)));
        }

        // 경계선 색: 같은 프로세스 안 핸드오프(Info)와 프로세스 사이 핸드오프(Accent). 기본 배치는 zones.csv server 열.
        var sameProcess = new StandardMaterial3D
        {
            AlbedoColor = UiKit.Info,
            EmissionEnabled = true,
            Emission = UiKit.Info,
            EmissionEnergyMultiplier = BorderEmissionEnergy,
        };
        var crossProcess = new StandardMaterial3D
        {
            AlbedoColor = UiKit.Accent,
            EmissionEnabled = true,
            Emission = UiKit.Accent,
            EmissionEnergyMultiplier = BorderEmissionEnergy,
        };
        for (var row = 0; row < ZoneLayout.ZoneRows; row++)
        {
            for (var column = 0; column < ZoneLayout.ZonesPerRow; column++)
            {
                var zoneId = ZoneLayout.IdAt(column, row);
                var minX = ZoneLayout.MinXOf(zoneId) * WorldScale;
                var minY = ZoneLayout.MinYOf(zoneId) * WorldScale;
                if (ZoneLayout.IdAt(column + 1, row) is var east and not 0)
                {
                    var material = ZoneLayout.IsSameProcess(zoneId, east) ? sameProcess : crossProcess;
                    world.AddChild(Strip(new Vector3(minX + size, BorderY, -(minY + (size / 2))),
                        new Vector3(BorderWidth, BorderHeight, size), material));
                }

                // 행 0 이 위쪽(y 가 큰 쪽)이라 다음 행은 이 존의 아래(minY) 변에 닿는다.
                if (ZoneLayout.IdAt(column, row + 1) is var south and not 0)
                {
                    var material = ZoneLayout.IsSameProcess(zoneId, south) ? sameProcess : crossProcess;
                    world.AddChild(Strip(new Vector3(minX + (size / 2), BorderY, -minY),
                        new Vector3(size, BorderHeight, BorderWidth), material));
                }
            }
        }

        var fence = new StandardMaterial3D { AlbedoColor = new Color("#5a4a3a"), Roughness = FenceRoughness };
        var alongX = new Vector3(width, FenceHeight, FenceThickness);
        var alongZ = new Vector3(FenceThickness, FenceHeight, depth);
        world.AddChild(Strip(new Vector3(width / 2, FenceY, 0), alongX, fence));
        world.AddChild(Strip(new Vector3(width / 2, FenceY, -depth), alongX, fence));
        world.AddChild(Strip(new Vector3(0, FenceY, -depth / 2), alongZ, fence));
        world.AddChild(Strip(new Vector3(width, FenceY, -depth / 2), alongZ, fence));

        AddProps(world, models);
        AddTrees(world, models, width, depth);
    }

    private static Label3D FloorText(string text, Int32 size, Vector3 position) => new()
    {
        Text = text,
        Font = UiKit.Font,
        FontSize = size,
        PixelSize = FloorTextPixelSize,
        Modulate = s_floorTextColor,
        OutlineSize = 0,
        RotationDegrees = s_floorTextRotationDegrees,
        Position = position,
        DoubleSided = false,
    };

    private static MeshInstance3D Strip(Vector3 position, Vector3 size, Material material) => new()
    {
        Mesh = new BoxMesh { Size = size },
        MaterialOverride = material,
        Position = position,
    };

    private static readonly string[] s_tallTrees = ["tree_pine", "tree_pine", "tree_oak", "tree_birch"];

    /// <summary>자리는 Shared/Data/props.csv(Tools/ZoneLayout/build-layout.mjs 가 무리 자리와 같이 만든다).</summary>
    private static void AddProps(Node3D world, ModelLibrary models)
    {
        foreach (var placement in GameData.Instance.PropTable.All)
        {
            var prop = models.CreateProp(placement.Model);
            prop.Position = ToWorld(ZoneLayout.MinXOf(placement.Zone) + placement.X,
                ZoneLayout.MinYOf(placement.Zone) + placement.Y);
            prop.RotationDegrees = new Vector3(0, placement.Angle, 0);
            world.AddChild(prop);
        }
    }

    /// <summary>
    /// 고정 시드라 창을 여러 개 띄워도 같은 자리에 선다. 큰 나무는 울타리 바깥에만 둔다: 비스듬히 보는 카메라라 안에 있으면 유닛과 칸을 가린다.
    /// </summary>
    private static void AddTrees(Node3D world, ModelLibrary models, float width, float depth)
    {
        var random = new Random(7);
        void Put(string model, Vector3 position)
        {
            var prop = models.CreateProp(model);
            prop.Position = position;
            prop.Rotation = new Vector3(0, (float)random.NextDouble() * Mathf.Tau, 0);
            world.AddChild(prop);
        }

        const float spacing = 8f;
        void Edge(Vector3 from, Vector3 along, Vector3 outward, float length)
        {
            for (var distance = (float)random.NextDouble() * spacing; distance < length;
                distance += spacing * (TreeSpacingMin + ((float)random.NextDouble() * TreeSpacingJitter)))
            {
                Put(s_tallTrees[random.Next(s_tallTrees.Length)], from + (along * distance)
                    + (outward * (TreeOutwardMin + ((float)random.NextDouble() * TreeOutwardJitter))));
            }
        }

        // 아래(화면 앞)
        Edge(Vector3.Zero, Vector3.Right, Vector3.Back, width);
        // 위(화면 안쪽)
        Edge(new Vector3(0, 0, -depth), Vector3.Right, Vector3.Forward, width);
        // 왼쪽
        Edge(Vector3.Zero, Vector3.Forward, Vector3.Left, depth);
        // 오른쪽
        Edge(new Vector3(width, 0, 0), Vector3.Forward, Vector3.Right, depth);
    }

    private sealed class Remote(CharacterView view, UnitKind kind, string name)
    {
        public CharacterView View { get; } = view;
        public UnitKind Kind { get; } = kind;
        public string Name { get; } = name;
        public BotKind BotKind { get; private set; }
        public BotState BotState { get; private set; }
        public float X { get; set; }
        public float Y { get; set; }
        public Int32 Hp { get; private set; }
        public Int32 MaxHp { get; private set; }

        /// <summary>내 존과 다르면 옆 존이 넘겨 준 고스트다.</summary>
        public UInt32 Zone { get; private set; }

        private string _zoneTag = string.Empty;
        private string _levelTag = string.Empty;

        public void SetLevel(Byte level) => _levelTag = LevelTag(level);

        /// <summary>머리 위 이름표 위 줄에 "[오프라인] 사냥 중"을 단다. 바뀌면 이름표를 다시 쓴다.</summary>
        public void SetBot(BotKind kind, BotState state)
        {
            if ((kind, state) == (BotKind, BotState))
            {
                return;
            }

            (BotKind, BotState) = (kind, state);
            SetHp(Hp, MaxHp);
        }

        public void SetHp(Int32 hp, Int32 maxHp)
        {
            (Hp, MaxHp) = (hp, maxHp);
            var botLine = BotDisplay.HeadLine(BotKind, BotState);
            var top = botLine.Length > 0 ? $"{botLine}\n" : string.Empty;
            View.DisplayName = hp > 0 ? $"{top}{_zoneTag}{Name}{_levelTag}  HP {hp}/{maxHp}"
                : $"{top}{_zoneTag}{Name}{_levelTag}  (쓰러짐)";
            View.SetFade(hp > 0 ? 1f : DeadFade);
            View.SetHp(hp, maxHp);
        }

        public void SetZone(UInt32 zone, UInt32 myZone)
        {
            Zone = zone;
            var tag = zone == myZone ? string.Empty : $"[존 {zone}] ";
            if (tag != _zoneTag)
            {
                _zoneTag = tag;
                SetHp(Hp, MaxHp);
            }
        }
    }
}
