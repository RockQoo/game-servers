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

    private const double MoveSendInterval = 0.05;    // 서버 틱(50ms)과 같다
    private const double HeartbeatInterval = 1.0;    // 서 있어도 좌표를 다시 알린다
    private const double PingInterval = 1.0;
    private const double AutoAttackInterval = 0.2;
    private const float ReflectNear = 10f;            // --reflect: 이 거리 안에 몬스터가 오면 켠다(사냥터 몹 어그로 10~12 안)
    private const double StandStillBeforeCast = 0.15; // 서버 틱 x 3
    private const double PickupRetryInterval = 0.5;
    private const float LootDetourRange = 25f;
    private const double ViewRefreshGrace = 0.5;     // 존이 바뀐 뒤 새 존의 출현 통지를 기다리는 시간(안 온 것은 지운다)
    private const float CharacterHeight = 1.7f;

    private readonly Main main_;
    private readonly LoginInfo login_;
    private readonly ClassSpec myClass_;
    private readonly Dictionary<long, Remote> others_ = [];
    private readonly Dictionary<long, (LootView View, float X, float Y, ushort Type)> loots_ = [];
    private readonly Dictionary<long, double> pickupSentAt_ = [];
    private readonly Dictionary<long, Packets.MailInfo> mails_ = [];
    private int mailsCutAtEnter_;
    private bool snapshotSeen_;

    /// <summary>화면에 둔 다른 플레이어·몬스터·룻 수. --fps-log 줄에 같이 찍는다.</summary>
    public string VisibleUnitCounts =>
        $"players={others_.Values.Count(unit => unit.Kind == UnitKind.Player)} monsters={others_.Values.Count(unit => unit.Kind == UnitKind.Monster)} loots={loots_.Count}";
    private readonly SortedDictionary<int, int> pickupRejected_ = [];
    private readonly HashSet<long> othersSeen_ = [];
    private readonly HashSet<long> monstersSeen_ = [];
    private readonly HashSet<long> ghostsSeen_ = [];
    private readonly HashSet<long> unconfirmed_ = [];
    private double unconfirmedUntil_;
    private readonly double[] skillReadyAt_ = new double[ClassTable.MaxSkills];
    private readonly CastLock cast_ = new();   // 시전이 끝나기 전엔 다른 기술을 보내지 않는다(서버가 Casting 으로 거절)
    private readonly SelfSkillCooldown selfSkill_ = new();
    private double steppedAt_ = -10;

    // 화면 동기 측정: 다른 유닛의 공격 결과보다 그 시전·투사체 통지를 얼마나 먼저 받았나.
    // 예고 하나는 공격 한 번에만 짝짓는다(범위 기술은 한 시전에 결과가 여럿 온다).
    private readonly SkillWarnings warnings_ = new();
    private int skillNotifies_;
    private int othersAttacks_;
    private int warnedAttacks_;
    private double leadSumMs_;
    private int myCastsCanceled_;
    private readonly List<uint> zonesVisited_ = [];
    private readonly Stopwatch clock_ = Stopwatch.StartNew();

    private Camera3D camera_ = null!;
    private Node3D actors_ = null!;
    private AoiOverlay aoi_ = null!;
    private CombatOverlay combat_ = null!;
    private SkillEffects skillEffects_ = null!;
    private HitFeel _hitFeel = null!;
    private readonly AttackPrediction _prediction = new();
    private bool pvp_;   // P
    private CharacterView? mine_;
    private Hud hud_ = null!;

    private bool entered_;
    private long myId_;
    private int myHp_;
    private int myMaxHp_;   // 서버와 같은 셈(직업 HP x 레벨 hp_pct). 레벨 업 통지가 오면 서버 값으로 덮는다
    private Packets.LevelInfo myLevel_;
    private int levelUps_;
    private long expGained_;   // 최대 레벨에서 버려진 양은 빠진다
    private double autoAttackAt_;
    private int attacksSent_;
    private int hits_;
    private int hitsAcross_;
    private int kills_;
    private int deaths_;
    private readonly SortedDictionary<byte, int> rejected_ = [];
    private uint zoneId_;
    private float x_, y_;
    private float serverX_ = float.NaN, serverY_ = float.NaN;
    private readonly MoveCorrection moveCorrection_ = new();
    private bool moveDirty_;
    private double moveSentAt_ = -10;
    private double pingSentAt_ = -10;
    private double rttMs_ = -1;
    // 카메라 배율(휠)을 평소(가까이)와 F3 시야 보기(5x5 가 다 들어오게)로 따로 기억한다.
    private const float MinZoom = 0.4f;
    private const float MaxZoom = 4f;
    private float playZoom_ = 0.9f;
    private float aoiZoom_ = 2.2f;
    private const float CameraTurnPerPixel = 0.008f;
    private float cameraYaw_;   // 우클릭 끌기로 도는 세로축 각(라디안), 0 = 북쪽을 보는 처음 방향
    private bool tour_;
    private bool gotoReached_;
    private int tourIndex_;

    // 존 가운데에서 한 칸(25) 비킨 점이라 몬스터 줄 위를 지나며 싸운다.
    // zones.csv 배치에서 만든다(존 수·번호를 가정하지 않는다). 작은 존에서는 비키는 거리를 한 변의 1/4 로 줄인다:
    // 목표가 존 밖이면 닿지 못해 순회가 멈춘다.
    private readonly (float X, float Y)[] tourPoints_ = [.. TourZones().Select(zone =>
    {
        var offset = Mathf.Min(AoiOverlay.CellSize, ZoneLayout.ZoneSize / 4);
        return (ZoneLayout.CenterOf(zone).X - offset, ZoneLayout.CenterOf(zone).Y - offset);
    })];
    private bool greeted_;
    private int handoffs_;
    private int chatsReceived_;
    private int lootsSeen_;
    private int pickupsSent_;
    private int pickedGold_;
    private int pickedItems_;
    private int grantedGold_;    // 처치 즉시 지급(requestPacketId 0 인 작업 결과)
    private int grantedItems_;
    private int reflectKills_;
    private int _knockbacks;
    private int _knockedMe;
    private int _dodges;
    private int _dodgedHits;
    private double _dodgeReadyAt;
    private double _dodgeLockUntil;
    private double _dodgeInvulnUntil;
    private double _nextAutoDodgeAt;
    private int _autoDodgeSide = 1;
    private Key _lastTapKey;
    private double _lastTapAt = -10;

    // 서버 쿨다운(받은 시각 기준)보다 조금 길게: 보낸 간격이 네트워크에서 좁혀져 도착해도 거절되지 않게.
    private const double DodgeCooldownSeconds = (Packets.DodgeCooldownMs / 1000.0) + 0.05;
    private const double DodgeLockSeconds = 0.4;      // 구르는 동안 걷기 입력을 막는다(연출 길이)
    private const double DoubleTapSeconds = 0.25;
    private double reflectUntil_;   // Now 기준
    private int reflectShownSeconds_ = -1;
    private long gold_ = -1;   // 서버가 처음 알려 주기 전엔 모른다

    public WorldScreen(Main main, LoginInfo login)
    {
        main_ = main;
        login_ = login;
        myClass_ = ClassOf((byte)login.Class) ?? GameData.Instance.Get<ClassSpec>((uint)CharacterClass.Knight)!.Value;
        myLevel_ = login.Level;
        myMaxHp_ = MaxHpFor(myLevel_);
        myHp_ = myMaxHp_;
        myMaxMp_ = MaxMpFor(myLevel_);
        myMp_ = myMaxMp_;
        tour_ = main.Options.Tour;
        pvp_ = main.Options.Pvp;
    }

    private double Now => clock_.Elapsed.TotalSeconds;

    public (float X, float Y) MyPosition => (x_, y_);
    public bool Entered => entered_;
    public uint ZoneId => zoneId_;
    public IEnumerable<(float X, float Y, bool Fresh)> OtherPositions =>
        others_.Values.Where(o => o.Kind == UnitKind.Player).Select(o => (o.X, o.Y, true));

    public override void _Ready()
    {
        var world = new Node3D();
        AddChild(world);
        Scenery.AddSkyAndSun(world);
        BuildGround(world, main_.Models);
        aoi_ = new AoiOverlay(WorldScale) { Visible = main_.Options.Aoi };
        world.AddChild(aoi_);
        combat_ = new CombatOverlay(WorldScale, myClass_);
        world.AddChild(combat_);
        skillEffects_ = new SkillEffects(WorldScale);
        world.AddChild(skillEffects_);
        _hitFeel = new HitFeel(world);
        AddChild(_hitFeel);
        actors_ = new Node3D();
        world.AddChild(actors_);
        BuildNpcs();
        pathMarkers_ = new Node3D();
        world.AddChild(pathMarkers_);
        botPanelOn_ = main_.Options.BotPanel;
        camera_ = new Camera3D { Fov = 55 };
        world.AddChild(camera_);

        hud_ = new Hud(this, main_, login_);
        AddChild(hud_);
        hud_.AddSystemLine($"{login_.Name}({myClass_.Name})(으)로 로그인했습니다. 기술 {SkillKeys()}. 존 배정을 기다립니다...");
        main_.Summary = () => entered_ ? BuildSummary() : null;
        UpdateCamera(1f);
    }

    public override void _ExitTree() => main_.Summary = null;

    // ---- 패킷 ----

    public void OnPacket(InboundPacket packet)
    {
        hud_.CountReceived();
        switch (packet.Id)
        {
            case PacketId.Z2CEnterZoneNotify:
                if (Packets.TryReadEnterZone(packet.Body, out var playerId, out var zoneId))
                {
                    OnEnterZone(playerId, zoneId);
                }

                break;

            case PacketId.Z2CPlayerSnapshot:
                if (Packets.TryReadPlayerSnapshot(packet.Body, out var snapshotLevel, out var snapshotGold, out var items, out var totalMails, out var mails))
                {
                    OnSnapshot(snapshotLevel, snapshotGold, items, totalMails, mails);
                }

                break;

            case PacketId.Z2CMoveNotify:
                if (Packets.TryReadMoves(packet.Body, out var moves))
                {
                    foreach (var move in moves)
                    {
                        OnMoveNotify(move.UnitId, move.Position.X, move.Position.Y);
                    }
                }

                break;

            case PacketId.Z2CMoveCorrect:
                if (moveCorrection_.OnCorrect(packet.Body, SendCorrectedMove) is { } corrected)
                {
                    OnMoveCorrect(corrected.X, corrected.Y);
                }

                break;

            case PacketId.Z2CUnitAppear:
                if (Packets.TryReadUnitAppear(packet.Body, out var units))
                {
                    foreach (var unit in units)
                    {
                        OnUnitAppear(unit);
                    }
                }

                break;

            case PacketId.Z2CUnitDisappear:
                if (Packets.TryReadUnitDisappear(packet.Body, out var gone))
                {
                    foreach (var unitId in gone)
                    {
                        OnUnitDisappear(unitId);
                    }
                }

                break;

            case PacketId.Z2CAttackNotify:
                if (Packets.Z2CAttackNotify.TryRead(packet.Body, out var attack))
                {
                    OnAttack(attack.Attacker, attack.Target, attack.Damage, attack.TargetHp, attack.Skill,
                        ((attack.AttackerAt.X, attack.AttackerAt.Y), (attack.TargetAt.X, attack.TargetAt.Y)), attack.ZoneId);
                    if (attack.KnockTo != attack.TargetAt)
                    {
                        OnKnockBack(attack.Target, attack.KnockTo.X, attack.KnockTo.Y);
                    }
                }

                break;

            case PacketId.Z2CSkillNotify:
                if (Packets.Z2CSkillNotify.TryRead(packet.Body, out var skillNotify))
                {
                    OnSkillNotify(skillNotify);
                }

                break;

            case PacketId.Z2CAttackRejected:
                if (Packets.TryReadAttackRejected(packet.Body, out var refused, out var refusedSkill, out var reason))
                {
                    rejected_[reason] = rejected_.GetValueOrDefault(reason) + 1;
                    // 미리 막아 둔 시전 기술이 거절되면 CastStart 가 오지 않는다.
                    cast_.OnRejected(refusedSkill);
                    if (_prediction.OnRejected(refusedSkill))
                    {
                        mine_?.CancelAttack();
                    }

                    if (selfSkill_.OnRejected(refusedSkill, reason, Now) is { } restore)
                    {
                        skillReadyAt_[restore.Slot] = restore.ReadyAt;   // 서버가 쓰지 않은 쿨다운을 되돌린다(Cooldown 이면 잠시 뒤 다시)
                    }
                    else if (AttackCooldown.OnRejected(myClass_.Skills, skillReadyAt_, refusedSkill, reason, Now) is { } retry)
                    {
                        skillReadyAt_[retry.Slot] = retry.ReadyAt;   // Cooldown 거절은 지연 차이라 잠시 뒤 다시
                    }

                    if (ViewOf(refused) is { } refusedView)
                    {
                        combat_.ShowRejected(mine_!.Position, refusedView.Position);
                    }

                    if (!tour_)
                    {
                        hud_.AddSystemLine($"서버가 공격을 거절했습니다: {RejectName(reason)}");
                    }
                }

                break;

            case PacketId.Z2CLevelUpNotify:
                if (Packets.TryReadLevelUp(packet.Body, out var leveled, out var newLevel, out var levelHp, out var levelMaxHp))
                {
                    OnLevelUp(leveled, newLevel, levelHp, levelMaxHp);
                }

                break;

            case PacketId.Z2CRespawnNotify:
                if (Packets.TryReadRespawn(packet.Body, out var revived, out var rx, out var ry, out var hp))
                {
                    OnRespawn(revived, rx, ry, hp);
                }

                break;

            case PacketId.Z2CChatNotify:
                if (Packets.TryReadChat(packet.Body, out var sender, out var text))
                {
                    chatsReceived_++;
                    var who = sender == myId_ ? login_.Name : $"#{sender}";
                    hud_.AddChatLine(who, text, sender == myId_);
                }

                break;

            case PacketId.Z2CTaskResult:
                if (Packets.TryReadTaskResult(packet.Body, out var errorCode, out var requestPacketId, out var tasks))
                {
                    OnTaskResult(errorCode, requestPacketId, tasks);
                }

                break;

            case PacketId.Z2CBotStateNotify:
                if (Packets.Z2CBotStateNotify.TryRead(packet.Body, out var botState))
                {
                    OnBotStateNotify(botState);
                }

                break;

            case PacketId.W2COfflineStart:
                if (Packets.W2COfflineStart.TryRead(packet.Body, out var offlineStart))
                {
                    OnOfflineStartResult(offlineStart.ErrorCode);
                }

                break;

            case PacketId.Z2CHpNotify:
                if (Packets.Z2CHpNotify.TryRead(packet.Body, out var hpNotify))
                {
                    OnHpNotify(hpNotify);
                }

                break;

            case PacketId.Z2CMpNotify:
                if (Packets.Z2CMpNotify.TryRead(packet.Body, out var mpNotify))
                {
                    OnMpNotify(mpNotify);
                }

                break;

            case PacketId.Z2CNpcShopBuyResult:
                if (Packets.Z2CNpcShopBuyResult.TryRead(packet.Body, out var buyResult))
                {
                    OnShopBuyResult(buyResult);
                }

                break;

            case PacketId.Z2CNpcShopSellResult:
                if (Packets.Z2CNpcShopSellResult.TryRead(packet.Body, out var sellResult))
                {
                    OnShopSellResult(sellResult);
                }

                break;

            case PacketId.Z2CItemUseResult:
                if (Packets.Z2CItemUseResult.TryRead(packet.Body, out var useResult))
                {
                    OnItemUseResult(useResult);
                }

                break;

            case PacketId.Z2CEcho:
                if (Packets.TryReadEcho(packet.Body, out var sentTicks))
                {
                    rttMs_ = (Stopwatch.GetTimestamp() - sentTicks) * 1000.0 / Stopwatch.Frequency;
                }

                break;
        }
    }

    public void OnLinkClosed(string reason) => hud_.ShowDisconnected(reason);

    private void OnEnterZone(long playerId, uint zoneId)
    {
        if (!ZoneLayout.IsValid(zoneId))
        {
            hud_.AddSystemLine($"모르는 존 번호를 받았습니다: {zoneId}");
            return;
        }

        var previous = zoneId_;
        myId_ = playerId;
        zoneId_ = zoneId;
        mpOrder_.Reset(zoneId);
        reflectUntil_ = 0;   // 새 존은 플레이어를 새로 만들어 반사 처치가 꺼져 있다
        zonesVisited_.Add(zoneId);

        if (!entered_)
        {
            // 전제: 서버는 입장 존 한가운데에 세운다(World ZoneLinkRegistry::FindEntryPoint).
            entered_ = true;
            (x_, y_) = ZoneLayout.CenterOf(zoneId);
            mine_ = new CharacterView(main_.Models.Create(myClass_.Model, CharacterHeight),
                CharacterHeight, MyLabel(), UiKit.Accent, mine: true);
            actors_.AddChild(mine_);
            mine_.Place(ToWorld(x_, y_));
            mine_.SetHp(myHp_, myMaxHp_);
            hud_.AddSystemLine($"존 {zoneId}에 입장했습니다 ({ZoneLayout.ProcessOf(zoneId)}).");
            hud_.Toast($"존 {zoneId}", ZoneLayout.ProcessOf(zoneId));
            Main.Log($"입장 zone={zoneId} player={playerId}");
        }
        else if (previous != zoneId)
        {
            handoffs_++;
            var crossProcess = ZoneLayout.ProcessOf(previous) != ZoneLayout.ProcessOf(zoneId);
            var route = crossProcess ? "다른 ZoneServer 프로세스로 핸드오프" : "같은 ZoneServer 안에서 이동";
            hud_.AddSystemLine($"존 {previous} → 존 {zoneId}: {route}");
            hud_.Toast($"존 {zoneId}", route);
            Main.Log($"존 이동 {previous}->{zoneId} crossProcess={crossProcess}");
        }

        // 전제: 입장 통지 뒤에 새 존이 둘레 전원을 출현 통지로 다시 보낸다. 여기서 지우면 경계마다 깜빡이므로
        // 표시만 하고 ViewRefreshGrace 안에 다시 오지 않은 것만 지운다.
        unconfirmed_.Clear();
        unconfirmed_.UnionWith(others_.Keys);
        unconfirmed_.UnionWith(loots_.Keys);
        unconfirmedUntil_ = Now + ViewRefreshGrace;
        pickupSentAt_.Clear();
        foreach (var other in others_.Values)
        {
            other.SetZone(ZoneLayout.ZoneIdOf(other.X, other.Y), zoneId_);
        }

        // 새 존은 내 좌표를 모른다: 바로 알려 그 존 사람들 화면에 내가 나타나게 한다.
        moveDirty_ = true;
        moveSentAt_ = -10;
    }

    private void OnMoveNotify(long mover, float x, float y)
    {
        if (mover == myId_)
        {
            (serverX_, serverY_) = (x, y);
            return;
        }

        // 모르는 유닛의 이동은 버린다: 누가 보이는지는 출현·사라짐 통지가 정한다.
        if (others_.TryGetValue(mover, out var other))
        {
            other.X = x;
            other.Y = y;
            other.View.MoveTo(ToWorld(x, y));
            other.SetZone(ZoneLayout.ZoneIdOf(x, y), zoneId_);
        }
    }

    // 송신 간격을 기다리지 않는다: 기다리는 동안 걸은 거리만큼 보정 좌표에서 멀어져 서버가 보정 기다림을 끝내지 않는다.
    private void SendCorrectedMove(PacketId id, byte[] body)
    {
        if (main_.Link is { Connected: true } link)
        {
            link.Send(id, body);
            hud_.CountSent();
        }
    }

    // 서버가 내 이동을 거절했다: 서버가 받아들인 마지막 요청 좌표로 바로 옮긴다(보간 없음). 그 좌표는 SendCorrectedMove 가 이미 보냈다.
    private void OnMoveCorrect(float x, float y)
    {
        (x_, y_) = (x, y);
        (serverX_, serverY_) = (x, y);
        mine_?.Place(ToWorld(x, y));
        moveDirty_ = false;
        moveSentAt_ = Now;
        hud_.AddSystemLine($"서버가 이동을 되돌렸습니다 ({x:F1}, {y:F1}).");
    }

    private void OnUnitAppear(Packets.UnitInfo unit)
    {
        if (unit.UnitId == myId_)
        {
            return;
        }

        unconfirmed_.Remove(unit.UnitId);

        if (unit.Kind == UnitKind.Loot)
        {
            if (!loots_.ContainsKey(unit.UnitId))
            {
                var type = (ushort)unit.Variant;
                var view = new LootView(type);
                actors_.AddChild(view);
                view.Position = ToWorld(unit.Position.X, unit.Position.Y);
                loots_[unit.UnitId] = (view, unit.Position.X, unit.Position.Y, type);
                lootsSeen_++;
            }

            return;
        }

        if (!others_.TryGetValue(unit.UnitId, out var other))
        {
            var monster = unit.Kind == UnitKind.Monster;
            var look = GameData.Instance.Get<MonsterLook>(unit.Variant) ?? MonsterLook.Unknown(unit.Variant);
            var height = monster ? look.Height : CharacterHeight;
            // 플레이어의 variant 는 직업 id. 모르는 직업이면 유닛 id 로 모델을 고른다.
            var playerClass = monster ? null : ClassOf(unit.Variant);
            var model = monster ? look.Model : playerClass?.Model ?? ModelLibrary.CharacterFor(unit.UnitId);
            Color? personal = monster ? null : ModelLibrary.ColorFor(unit.UnitId);
            var view = new CharacterView(main_.Models.Create(model, height), height, string.Empty,
                personal ?? UiKit.Danger, mine: false, ringColor: personal);
            actors_.AddChild(view);
            view.Place(ToWorld(unit.Position.X, unit.Position.Y));
            other = new Remote(view, unit.Kind, monster ? look.Name : $"#{unit.UnitId % 10000}{ClassTag(playerClass)}");
            others_[unit.UnitId] = other;

            if (monster ? monstersSeen_.Add(unit.UnitId) : othersSeen_.Add(unit.UnitId))
            {
                Main.Log($"{(monster ? "몬스터" : "다른 플레이어")} 발견 unit={unit.UnitId} zone={zoneId_}");
            }
        }

        other.X = unit.Position.X;
        other.Y = unit.Position.Y;
        other.View.MoveTo(ToWorld(unit.Position.X, unit.Position.Y));
        other.SetLevel(unit.Level);   // 몬스터는 0 = 표시 안 함
        other.SetBot(unit.BotKind, unit.BotState);
        NoteBotSeen(unit.UnitId, unit.BotKind);
        other.SetHp(unit.Hp, unit.MaxHp);

        var unitZone = ZoneLayout.ZoneIdOf(unit.Position.X, unit.Position.Y);
        other.SetZone(unitZone, zoneId_);
        if (unitZone != zoneId_ && ghostsSeen_.Add(unit.UnitId))
        {
            Main.Log($"경계 너머 유닛 발견 unit={unit.UnitId} zone={unitZone} myZone={zoneId_}");
        }
    }

    private void OnUnitDisappear(long unitId)
    {
        unconfirmed_.Remove(unitId);
        if (others_.Remove(unitId, out var other))
        {
            other.View.QueueFree();
        }

        if (loots_.Remove(unitId, out var loot))
        {
            // 누가 주웠는지는 통지에 없다: 줍는 거리 안의 가장 가까운 플레이어로 짐작하고, 없으면 시간이 지난 것으로 본다.
            if (TakerOf(loot.X, loot.Y) is { } taker)
            {
                loot.View.FlyTo(taker, CharacterHeight * 0.6f);
            }
            else
            {
                loot.View.Vanish();
            }

            pickupSentAt_.Remove(unitId);
        }
    }

    private CharacterView? TakerOf(float x, float y)
    {
        var reach = Pickup.Range + 1f;
        var bestDistance = reach * reach;
        CharacterView? best = null;
        if (mine_ is not null && myHp_ > 0)
        {
            var distance = ((x - x_) * (x - x_)) + ((y - y_) * (y - y_));
            if (distance <= bestDistance)
            {
                (best, bestDistance) = (mine_, distance);
            }
        }

        foreach (var other in others_.Values)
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
    private void OnTaskResult(int errorCode, ushort requestPacketId, Packets.TaskRecord[] tasks)
    {
        var pickup = requestPacketId == (ushort)PacketId.C2ZPickup;
        var granted = requestPacketId == 0;
        if (errorCode != 0)
        {
            if (pickup)
            {
                pickupRejected_[errorCode] = pickupRejected_.GetValueOrDefault(errorCode) + 1;
            }

            return;
        }

        foreach (var task in tasks)
        {
            // 묶음 삭제(ItemDel)는 팔거나 먹어서 생긴다: 얻은 것이 아니다.
            if (bag_.TryApply(task, out var changed, out var removed))
            {
                if (!removed)
                {
                    OnItemPicked(pickup, granted, changed.TemplateId);
                }

                continue;
            }

            switch (task.Kind)
            {
                case TaskKinds.CurrencyUpdate when TaskKinds.TryReadCurrencyUpdate(task, out var currency, out var before)
                                                   && currency.Type == CurrencyType.Gold:
                    var gained = currency.Amount - before.Amount;
                    gold_ = currency.Amount;
                    hud_.SetGold(gold_, gained);
                    if (granted)
                    {
                        grantedGold_++;
                    }

                    if (pickup || granted)
                    {
                        pickedGold_ += pickup ? 1 : 0;
                        hud_.AddSystemLine($"골드 +{gained} (합계 {gold_})");
                        mine_?.ShowGain($"+{gained} G", LootView.ColorOf(LootView.Gold));
                        FlyIntoBag(LootView.Gold);
                    }

                    break;

                case TaskKinds.LevelUpdate when TaskKinds.TryReadLevelUpdate(task, out var level, out var previousLevel):
                    OnLevelTask(level, previousLevel);
                    break;

                case TaskKinds.MailAdd when TaskKinds.TryReadMailAdd(task, out var mail, out _):
                    mails_[mail.MailId] = mail;
                    hud_.AddSystemLine($"우편이 왔습니다: {mail.Title} (우편 ID {mail.MailId})");
                    break;

                case TaskKinds.MailDel when TaskKinds.TryReadMailDel(task, out _, out var mail):
                    mails_.Remove(mail.MailId);
                    hud_.AddSystemLine(requestPacketId == 0
                        ? $"우편이 만료되어 사라졌습니다: {mail.Title} (우편 ID {mail.MailId})"
                        : $"우편을 삭제했습니다: {mail.Title} (우편 ID {mail.MailId})");
                    break;
            }
        }

        RefreshInventory();
    }

    /// <summary>존을 옮길 때마다 다시 오므로 통째로 덮는다.</summary>
    private void OnSnapshot(Packets.LevelInfo level, long gold, List<Packets.ItemStack> items, int totalMails, List<Packets.MailInfo> mails)
    {
        myLevel_ = level;
        myMaxHp_ = MaxHpFor(level);
        myMaxMp_ = MaxMpFor(level);
        hud_.SetLevel(myLevel_, leveledUp: false);
        if (mine_ is not null)
        {
            mine_.DisplayName = MyLabel();
            mine_.SetHp(myHp_, myMaxHp_);
        }

        gold_ = gold;
        hud_.SetGold(gold_, 0);
        bag_.Reset(items);

        mails_.Clear();
        foreach (var mail in mails)
        {
            mails_[mail.MailId] = mail;
        }

        mailsCutAtEnter_ = Math.Max(0, totalMails - mails.Count);
        RefreshInventory();
        if (!snapshotSeen_)
        {
            snapshotSeen_ = true;
            SendTestMails(main_.Options.SendMail);
            if (main_.Options.Open == "bag")
            {
                hud_.ToggleBag();
            }
            else if (main_.Options.Open == "mail")
            {
                hud_.ToggleMail();
            }
        }
        Main.Log($"입장 스냅샷 gold={gold} stacks={items.Count} mails={mails.Count}/{totalMails}");
    }

    private void RefreshInventory()
    {
        var stacks = bag_.Ordered().ToList();
        hud_.SetBag(stacks);
        hud_.SetShopState(gold_, stacks);
        hud_.SetMails([.. mails_.Values.OrderByDescending(mail => mail.MailId)], mailsCutAtEnter_);
    }

    private void FlyIntoBag(ushort type)
    {
        if (mine_ is null)
        {
            return;
        }

        var head = mine_.GlobalPosition + new Vector3(0, CharacterHeight, 0);
        if (!camera_.IsPositionBehind(head))
        {
            hud_.FlyIntoBag(camera_.UnprojectPosition(head), type);
        }
    }

    /// <summary>확인용(<c>--send-mail=N</c>): 결과는 MailAdd 태스크로 돌아와 우편함에 들어간다.</summary>
    private void SendTestMails(int count)
    {
        if (main_.Link is not { Connected: true } link)
        {
            return;
        }

        for (var index = 1; index <= count; index++)
        {
            var title = $"테스트 우편 {index} ({DateTime.Now:HH:mm:ss})";
            link.Send(PacketId.C2ZMailAdd, Packets.MailAdd(title, $"{login_.Name}에게 보낸 {index}번째 테스트 우편입니다.\n본문 줄바꿈과 한글이 그대로 오는지 확인합니다.", 3600L * index));
            hud_.CountSent();
        }
    }

    public void DeleteMail(long mailId)
    {
        if (mailId != 0 && main_.Link is { Connected: true } link)
        {
            link.Send(PacketId.C2ZMailDel, Packets.MailDel(mailId));
            hud_.CountSent();
        }
    }

    private void OnItemPicked(bool pickup, bool granted, ushort type)
    {
        if (!pickup && !granted)
        {
            return;
        }

        pickedItems_ += pickup ? 1 : 0;
        grantedItems_ += granted ? 1 : 0;
        var total = bag_.CountOf(type);
        hud_.AddSystemLine($"{LootView.NameOf(type)} 획득 (이번 접속 {total}개)");
        mine_?.ShowGain($"+{LootView.NameOf(type)}", LootView.ColorOf(type).Lightened(0.2f));
        FlyIntoBag(type);
    }

    /// <summary>한 명만 받는지는 서버가 정한다: 거절되면 결과로 오고, 주워지면 사라짐 통지가 온다.</summary>
    private void TryPickupNearby(double now)
    {
        if (myHp_ <= 0 || main_.Link is not { Connected: true } link)
        {
            return;
        }

        // 조금 안쪽에서만 보낸다: 내 좌표가 서버에 닿기 전이면 거리 밖으로 거절된다.
        const float reach = Pickup.Range - 0.5f;
        foreach (var (lootId, loot) in loots_)
        {
            var dx = loot.X - x_;
            var dy = loot.Y - y_;
            if ((dx * dx) + (dy * dy) > reach * reach || now - pickupSentAt_.GetValueOrDefault(lootId, -10) < PickupRetryInterval)
            {
                continue;
            }

            pickupSentAt_[lootId] = now;
            link.Send(PacketId.C2ZPickup, Packets.Pickup(lootId));
            hud_.CountSent();
            pickupsSent_++;
        }
    }

    private (float X, float Y)? NearestLoot()
    {
        (float X, float Y)? best = null;
        var bestDistance = LootDetourRange * LootDetourRange;
        foreach (var loot in loots_.Values)
        {
            var distance = ((loot.X - x_) * (loot.X - x_)) + ((loot.Y - y_) * (loot.Y - y_));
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
        skillNotifies_++;
        var spec = GameData.Instance.Get<SkillSpec>(notify.Skill);
        var mine = notify.Caster == myId_;
        switch (notify.Phase)
        {
            case SkillPhase.CastStart:
                if (spec is { } cast)
                {
                    skillEffects_.ShowCast(notify.Caster, cast, (notify.CasterAt.X, notify.CasterAt.Y), (notify.AimAt.X, notify.AimAt.Y), notify.DurationMs / 1000.0);
                }

                if (mine)
                {
                    cast_.OnCastStart(notify.DurationMs, Now);
                    if (!tour_ && !main_.Options.Fight)
                    {
                        hud_.AddSystemLine($"{spec?.Name ?? $"기술 {notify.Skill}"} 시전 중 ({notify.DurationMs / 1000.0:0.0#}초, 움직이면 취소)");
                    }
                }

                break;

            case SkillPhase.CastCancel:
                skillEffects_.CancelCast(notify.Caster);
                warnings_.OnNotify(notify.Caster, notify.Skill, notify.Target, notify.Phase, notify.DurationMs, Now);
                if (mine)
                {
                    cast_.OnCastCancel();
                    myCastsCanceled_++;
                    if (!tour_ && !main_.Options.Fight)
                    {
                        hud_.AddSystemLine($"{spec?.Name ?? $"기술 {notify.Skill}"} 시전이 취소되었습니다.");
                    }
                }

                return;

            case SkillPhase.Launch:
                var from = ViewOf(notify.Caster)?.Position ?? ToWorld(notify.CasterAt.X, notify.CasterAt.Y);
                var target = notify.Target;
                skillEffects_.ShowProjectile(from, ToWorld(notify.AimAt.X, notify.AimAt.Y), () => ViewOf(target)?.Position, notify.DurationMs / 1000.0);
                break;

            case SkillPhase.EffectStart:
                // 예고·투사체가 없어 화면 동기 측정에서 뺀다(return).
                if (mine)
                {
                    if (selfSkill_.OnEffectStart(notify.Skill, Now) is { } confirmed)
                    {
                        skillReadyAt_[confirmed.Slot] = confirmed.ReadyAt;   // 쿨다운은 받은 시각부터: 서버보다 먼저 끝나지 않게
                    }

                    reflectUntil_ = Now + (notify.DurationMs / 1000.0);
                    hud_.AddSystemLine($"{spec?.Name ?? $"기술 {notify.Skill}"} 켜짐 ({notify.DurationMs / 1000.0:0.#}초 동안 나를 때린 몬스터는 바로 쓰러집니다)");
                    RefreshReflectLabel();
                }

                return;
        }

        if (!mine)
        {
            warnings_.OnNotify(notify.Caster, notify.Skill, notify.Target, notify.Phase, notify.DurationMs, Now);
        }
    }

    // 회피 예측: 보내는 즉시 도착 자리로 옮긴다. 아직 안 보낸 걸음을 먼저 보내 서버가 회피 거리를 지금 자리에서 재게 한다.
    // 서버가 거절하면 Z2CMoveCorrect 가 평소처럼 되돌린다.
    private void TryDodge(Vector2 direction)
    {
        if (myHp_ <= 0 || direction == Vector2.Zero || Now < _dodgeReadyAt || main_.Link is not { Connected: true } link)
        {
            return;
        }

        if (moveDirty_)
        {
            link.Send(PacketId.C2ZMove, Packets.Move(x_, y_));
        }

        const float edge = 0.01f;
        var step = direction.Normalized() * (Packets.DodgeDistance - 0.01f);
        var to = (X: Math.Clamp(x_ + step.X, edge, ZoneLayout.WorldMaxX - edge), Y: Math.Clamp(y_ + step.Y, edge, ZoneLayout.WorldMaxY - edge));
        link.Send(PacketId.C2ZDodge, new Packets.C2ZDodge(new Packets.Position(to.X, to.Y)).ToBytes());
        hud_.CountSent();

        (x_, y_) = to;
        moveDirty_ = false;
        moveSentAt_ = Now;
        steppedAt_ = Now;
        _dodgeReadyAt = Now + DodgeCooldownSeconds;
        _dodgeLockUntil = Now + DodgeLockSeconds;
        _dodgeInvulnUntil = Now + (Packets.DodgeInvulnMs / 1000.0);
        _dodges++;
        mine_?.Dodge(ToWorld(to.X, to.Y), blink: myClass_.Key == "mage");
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

        var doubled = key == _lastTapKey && Now - _lastTapAt <= DoubleTapSeconds;
        (_lastTapKey, _lastTapAt) = doubled ? (Key.None, -10) : (key, Now);
        if (doubled)
        {
            TryDodge(ScreenToGround(pressed));
        }

        return doubled;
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
    private void OnKnockBack(long target, float x, float y)
    {
        if (target == myId_)
        {
            // 서버는 이 좌표를 되보낼 때까지 그 전에 보낸 내 이동을 버린다(EMoveReject.Knocked). 바로 되보낸다.
            (x_, y_) = (x, y);
            (serverX_, serverY_) = (x, y);
            SendCorrectedMove(PacketId.C2ZMove, Packets.Move(x, y));
            moveDirty_ = false;
            moveSentAt_ = Now;
            _dodgeLockUntil = Math.Max(_dodgeLockUntil, Now + 0.2);
            _knockedMe++;
        }

        if (ViewOf(target) is { } view)
        {
            view.KnockTo(ToWorld(x, y));
            _knockbacks++;
        }
    }

    private void OnAttack(long attacker, long target, int damage, int targetHp, byte skill,
                          ((float X, float Y) From, (float X, float Y) To)? server, uint notifyZoneId)
    {
        if (attacker != myId_)
        {
            othersAttacks_++;
            if (warnings_.OnResult(attacker, skill, target, Now) is { } lead)
            {
                warnedAttacks_++;
                leadSumMs_ += lead * 1000;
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

            if (attacker != myId_ || !_prediction.OnResult(skill, Now))
            {
                attackerView.PlayAttack();
            }
        }

        targetView?.PlayHit(damage, mine: target == myId_);
        if (target == myId_ && damage == 0 && Now < _dodgeInvulnUntil + 0.5 && Now >= reflectUntil_)
        {
            _dodgedHits++;
        }

        var skillSpec = GameData.Instance.Get<SkillSpec>(skill);
        // 반사 처치(자기 기술)는 몰이 사냥에서 한꺼번에 많이 나서 불꽃·멈춤 없이 숫자만 띄운다. 0 피해(막음)도 같다.
        if (targetView is not null && damage > 0 && skillSpec is not { IsSelf: true })
        {
            _hitFeel.OnHit(targetView.Position, attackerView?.Position, byMe: attacker == myId_, onMe: target == myId_, killed: targetHp == 0);
        }
        combat_.ShowAttack(attackerView?.Position, targetView?.Position, server, skillSpec?.IsProjectile ?? false);

        if (attacker == myId_)
        {
            hits_++;
            if (targetHp == 0)
            {
                kills_++;
                reflectKills_ += skillSpec is { IsSelf: true } ? 1 : 0;
                Main.Log($"처치 unit={target}");
            }

            var across = server is { } judgedAt && ZoneLayout.ZoneIdOf(judgedAt.To.X, judgedAt.To.Y) != ZoneLayout.ZoneIdOf(judgedAt.From.X, judgedAt.From.Y);
            if (across)
            {
                hitsAcross_++;
            }

            // 자동 순회 중엔 줄이 너무 많아 알리지 않는다.
            if (!tour_)
            {
                var who = others_.GetValueOrDefault(target) is { Kind: UnitKind.Player } ? "플레이어" : "몬스터";
                var judged = string.Empty;
                if (server is { } s && skillSpec is not { IsSelf: true })   // 반사 처치는 사거리가 없다
                {
                    var distance = MathF.Sqrt(((s.To.X - s.From.X) * (s.To.X - s.From.X)) + ((s.To.Y - s.From.Y) * (s.To.Y - s.From.Y)));
                    var range = skillSpec?.Range ?? 0f;
                    judged = across
                        ? $" · 서버 판정 거리 {distance:F1} (사거리 {range:0.#} + 경계 여유 {Skills.GhostRangeSlack:F0}, 존 {ZoneLayout.ZoneIdOf(s.To.X, s.To.Y)})"
                        : $" · 서버 판정 거리 {distance:F1} (사거리 {range:0.#})";
                }

                var name = skillSpec?.Name ?? "공격";
                hud_.AddSystemLine(targetHp == 0 ? $"{name}: {who}에게 {damage} 피해, 쓰러뜨렸습니다.{judged}" : $"{name}: {who}에게 {damage} 피해 (남은 HP {targetHp}){judged}");
            }
        }
        // 옛 존 피격은 새 존 입장 HP 보다 늦게 닿을 수 있다(OnHpNotify 와 같은 거르기). 거른 통지는 HUD 줄·쓰러짐 집계에도 쓰지 않는다.
        var mine = target == myId_;
        var ownAccepted = mine && OwnHpFilter.Accept(notifyZoneId, zoneId_);
        if (attacker != myId_ && ownAccepted && !(damage == 0 && Now < reflectUntil_))   // 반사로 막은 타격(0)은 처치 줄이 따로 나온다
        {
            hud_.AddSystemLine($"{damage} 피해를 받았습니다 (HP {targetHp})");
        }

        if (ownAccepted)
        {
            myHp_ = targetHp;
            mine_!.DisplayName = MyLabel();
            mine_.SetHp(myHp_, myMaxHp_);

            if (targetHp == 0)
            {
                deaths_++;
                hud_.AddSystemLine("쓰러졌습니다. 잠시 뒤 그 자리에서 일어납니다.");
            }
        }
        else if (!mine && others_.TryGetValue(target, out var other))
        {
            other.SetHp(targetHp, other.MaxHp);
        }
    }

    private void OnRespawn(long unitId, float x, float y, int hp)
    {
        if (unitId == myId_)
        {
            // 쓰러지기 직전 보낸 이동은 서버가 지웠을 수 있다: 서버는 다음 이동을 이 좌표에서 잰다.
            (x_, y_) = (x, y);
            (serverX_, serverY_) = (x, y);
            mine_?.Place(ToWorld(x, y));
            myHp_ = hp;
            mine_!.DisplayName = MyLabel();
            mine_.SetHp(myHp_, myMaxHp_);
            return;
        }

        if (others_.TryGetValue(unitId, out var other))
        {
            other.X = x;
            other.Y = y;
            other.View.Place(ToWorld(x, y));
            other.SetHp(hp, other.MaxHp);
        }
    }

    private CharacterView? ViewOf(long unitId) => unitId == myId_ ? mine_ : others_.GetValueOrDefault(unitId)?.View;

    private string MyLabel() => $"{login_.Name}{ClassTag(myClass_)}{LevelTag(myLevel_.Level)}  HP {myHp_}{(myMaxMp_ > 0 ? $"  MP {myMp_}" : string.Empty)}{ReflectTag()}";

    private static string LevelTag(byte level) => level > 0 ? $" Lv {level}" : string.Empty;

    // 서버 LevelSpec::ScaleMp 와 같은 셈이어야 한다(직업 MP 0 이면 0, 아니면 버림·1 이상). 입장·레벨 업 뒤 Z2CMpNotify 가 서버 값으로 덮는다.
    private int MaxMpFor(Packets.LevelInfo level)
    {
        var levels = GameData.Levels;
        var spec = levels.Rows.TryGetValue(level.Level, out var row) ? row : levels.All[^1];
        return myClass_.MaxMp <= 0 ? 0 : Math.Max(1, (int)((long)myClass_.MaxMp * spec.MpPct / 100));
    }

    // 서버 LevelSpec::ScaleHp 와 같은 셈이어야 한다(버림, 1 이상).
    private int MaxHpFor(Packets.LevelInfo level)
    {
        var levels = GameData.Levels;
        var spec = levels.Rows.TryGetValue(level.Level, out var row) ? row : levels.All[^1];
        return Math.Max(1, (int)((long)myClass_.MaxHp * spec.HpPct / 100));
    }

    /// <summary>
    /// 숫자만 덮는다. 레벨 업 표시(최대 HP·이름표·알림)는 뒤에 오는 <see cref="PacketId.Z2CLevelUpNotify"/>가 한다:
    /// 태스크는 숫자의 정답, 통지는 둘레 표시용.
    /// </summary>
    private void OnLevelTask(Packets.LevelInfo level, Packets.LevelInfo previous)
    {
        var gained = GameData.Levels.TotalExp(level) - GameData.Levels.TotalExp(previous);
        expGained_ += Math.Max(0, gained);
        myLevel_ = level;
        hud_.SetLevel(myLevel_, leveledUp: level.Level > previous.Level);
        if (gained > 0)
        {
            mine_?.ShowGain($"+{gained} EXP", new Color("#9fd4ff"));
        }
    }

    private void OnLevelUp(long unitId, byte level, int hp, int maxHp)
    {
        if (unitId == myId_)
        {
            levelUps_++;
            myLevel_ = myLevel_ with { Level = level };
            (myHp_, myMaxHp_) = (hp, maxHp);
            mine_!.DisplayName = MyLabel();
            mine_.SetHp(myHp_, myMaxHp_);
            mine_.ShowGain($"LEVEL UP!  Lv {level}", UiKit.Accent);
            hud_.SetLevel(myLevel_, leveledUp: true);
            hud_.Toast("레벨 업!", $"Lv {level}  ·  최대 HP {maxHp}");
            hud_.AddSystemLine($"레벨이 올랐습니다: Lv {level} (최대 HP {maxHp})");
            Main.Log($"레벨 업 level={level} maxHp={maxHp}");
            return;
        }

        if (others_.TryGetValue(unitId, out var other))
        {
            other.SetLevel(level);
            other.SetHp(hp, maxHp);
            if (other.Kind == UnitKind.Player && !tour_)
            {
                hud_.AddSystemLine($"#{unitId % 10000} 이(가) Lv {level} 이 되었습니다");
            }
        }
    }

    private string ReflectTag() => ReflectSecondsLeft() is > 0 and var left ? $"  [반사 {left}]" : string.Empty;

    private int ReflectSecondsLeft() => (int)Math.Ceiling(Math.Max(0, reflectUntil_ - Now));

    // 남은 초가 바뀔 때만 다시 쓴다: 프레임마다 글자를 바꾸지 않게.
    private void RefreshReflectLabel()
    {
        var left = ReflectSecondsLeft();
        if (left != reflectShownSeconds_ && mine_ is not null)
        {
            reflectShownSeconds_ = left;
            mine_.DisplayName = MyLabel();
        }
    }

    private static ClassSpec? ClassOf(byte classId) => GameData.Instance.Get<ClassSpec>(classId);

    private static string ClassTag(ClassSpec? spec) => spec is { } known ? $" [{known.Name}]" : string.Empty;

    private string SkillKeys() => string.Join(" · ", myClass_.Skills.Select((skill, index) => $"{index + 1} {skill.Name}"));

    /// <summary>
    /// 판정은 서버가 한다: 여기서 거르는 것은 보내 봐야 거절될 것(사거리 밖·쿨다운·시전 중)뿐이다.
    /// <paramref name="slot"/>이 없으면(자동 공격) 뒤 칸(큰 기술)부터 고른다.
    /// </summary>
    private void TryAttackNearest(int? slot = null)
    {
        if (myHp_ <= 0 || main_.Link is not { Connected: true } link)
        {
            return;
        }

        var manual = slot is not null;
        if (slot is { } pressed && pressed >= myClass_.Skills.Count)
        {
            hud_.AddSystemLine($"{myClass_.Name}의 기술은 {SkillKeys()}입니다.");
            return;
        }

        if (slot is { } self && myClass_.Skills[self].IsSelf)
        {
            TryUseSelfSkill(self, manual: true);
            return;
        }

        if (cast_.IsCasting(Now))
        {
            if (manual)
            {
                hud_.AddSystemLine($"시전 중입니다 ({cast_.Until - Now:F1}초).");
            }

            return;
        }

        // 다른 존 대상은 서버가 사거리에 여유를 더하므로 여기서도 더한다(Docs/zone-boundary-combat.html).
        // 가장 가까운 하나만 보면 안 된다: 그것이 사거리 밖일 때 조금 더 멀지만 여유 덕에 닿는 다른 존 대상을 놓친다.
        var candidates = others_
            .Where(pair => pair.Value.Hp > 0 && (pair.Value.Kind == UnitKind.Monster || (pvp_ && pair.Value.Kind == UnitKind.Player)))
            .Select(pair => (pair.Key, pair.Value.Kind,
                Distance: MathF.Sqrt(((pair.Value.X - x_) * (pair.Value.X - x_)) + ((pair.Value.Y - y_) * (pair.Value.Y - y_))),
                Slack: ZoneLayout.ZoneIdOf(pair.Value.X, pair.Value.Y) == zoneId_ ? 0f : Skills.GhostRangeSlack))
            .OrderBy(candidate => candidate.Distance)
            .ToList();
        var nearest = candidates.FirstOrDefault();
        if (nearest.Key == 0)
        {
            if (manual)
            {
                hud_.AddSystemLine(pvp_ ? "보이는 대상이 없습니다." : "보이는 몬스터가 없습니다. (P: 플레이어도 대상에)");
            }

            return;
        }

        // 걷는 중엔 시전 없는 기술만: 걸으면 서버가 시전을 취소한다. 막 멈춘 직후도 걷는 것으로 본다(마지막 이동이 다음 서버 틱에 들어간다).
        var walking = tour_ || (main_.Options.Goto is not null && !gotoReached_) || Now - steppedAt_ < StandStillBeforeCast;
        int[] order = slot is { } only
            ? [only]
            : [.. Enumerable.Range(0, myClass_.Skills.Count).Reverse()
                .Where(index => !myClass_.Skills[index].IsSelf && (!walking || myClass_.Skills[index].CastMs == 0))];
        foreach (var index in order)
        {
            var skill = myClass_.Skills[index];
            var target = candidates.FirstOrDefault(candidate => candidate.Distance <= skill.Range + candidate.Slack);
            if (target.Key == 0)
            {
                if (manual)
                {
                    var what = nearest.Kind == UnitKind.Player ? "플레이어" : "몬스터";
                    var slack = nearest.Slack > 0 ? $" + 경계 여유 {nearest.Slack:F0}" : string.Empty;
                    hud_.AddSystemLine($"{skill.Name} 사거리({skill.Range:0.#}{slack}) 밖입니다. 가장 가까운 {what}까지 {nearest.Distance:F1}");
                }

                continue;
            }

            if (Now < skillReadyAt_[index])
            {
                if (manual)
                {
                    hud_.AddSystemLine($"{skill.Name} 재사용 대기 중 ({skillReadyAt_[index] - Now:F1}초)");
                }

                continue;
            }

            if (!HasMpFor(skill, manual))
            {
                continue;
            }

            link.Send(PacketId.C2ZAttack, Packets.Attack(skill.NeedsTarget ? target.Key : 0, skill.Id));
            hud_.CountSent();
            // 시전 기술은 서버의 시전 시작 통지가 동작을 정하므로 예측하지 않는다.
            if (skill.CastMs == 0 && mine_ is not null)
            {
                if (ViewOf(target.Key) is { } targetView)
                {
                    mine_.FaceTowards(targetView.Position);
                }

                mine_.PlayAttack();
                _prediction.OnSent(skill.Id, Now);
            }

            skillReadyAt_[index] = AttackCooldown.OnSent(Now, skill.Cooldown);
            // 시전 통지가 오기 전에도 다른 기술을 보내지 않게 미리 막는다(통지가 오면 그 값으로 맞추고, 거절되면 푼다).
            cast_.OnSent(skill, Now);
            attacksSent_++;
            return;
        }
    }

    /// <summary>결과는 EffectStart 통지로 온다.</summary>
    private void TryUseSelfSkill(int index, bool manual)
    {
        if (myHp_ <= 0 || main_.Link is not { Connected: true } link)
        {
            return;
        }

        var skill = myClass_.Skills[index];
        if (!SelfSkillCooldown.CanSend(cast_.IsCasting(Now), Now, skillReadyAt_[index]))
        {
            if (manual)
            {
                hud_.AddSystemLine(cast_.IsCasting(Now)
                    ? $"시전 중입니다 ({cast_.Until - Now:F1}초)."
                    : $"{skill.Name} 재사용 대기 중 ({skillReadyAt_[index] - Now:F1}초)");
            }

            return;
        }

        if (!HasMpFor(skill, manual))
        {
            return;
        }

        link.Send(PacketId.C2ZAttack, Packets.Attack(0, skill.Id));
        hud_.CountSent();
        // 미리 쿨다운을 건다. 서버가 거절하면(Z2CAttackRejected) 보내기 전 값으로 되돌린다.
        skillReadyAt_[index] = selfSkill_.OnSent(skill.Id, index, skillReadyAt_[index], Now, skill.Cooldown);
        attacksSent_++;
    }

    private void TryAutoReflect()
    {
        var index = myClass_.Skills.Select((skill, slot) => skill.IsSelf ? slot : -1).FirstOrDefault(slot => slot >= 0, -1);
        if (index < 0 || Now < reflectUntil_ || Now < skillReadyAt_[index])
        {
            return;
        }

        var near = others_.Values.Any(other => other.Kind == UnitKind.Monster && other.Hp > 0
            && ((other.X - x_) * (other.X - x_)) + ((other.Y - y_) * (other.Y - y_)) <= ReflectNear * ReflectNear);
        if (near)
        {
            TryUseSelfSkill(index, manual: false);
        }
    }

    // ---- 프레임 ----

    public override void _Process(double delta)
    {
        if (!entered_ || main_.Link is not { Connected: true } link)
        {
            return;
        }

        var dt = (float)delta;
        MoveLocal(dt);
        mine_!.MoveTo(ToWorld(x_, y_));

        var now = Now;
        if (now - moveSentAt_ >= HeartbeatInterval)
        {
            moveDirty_ = true;
        }

        if (moveDirty_ && now - moveSentAt_ >= MoveSendInterval)
        {
            link.Send(PacketId.C2ZMove, Packets.Move(x_, y_));
            hud_.CountSent();
            moveSentAt_ = now;
            moveDirty_ = false;
        }

        if (now - pingSentAt_ >= PingInterval)
        {
            link.Send(PacketId.C2ZEcho, Packets.Echo(Stopwatch.GetTimestamp()));
            hud_.CountSent();
            pingSentAt_ = now;
        }

        if (tour_ && !greeted_)
        {
            greeted_ = true;
            SendChat($"안녕하세요, {login_.Name}입니다");
        }

        if (main_.Options.Dodge && gotoReached_ && now >= _nextAutoDodgeAt)
        {
            // 확인용: 제자리 전투 중 좌우로 번갈아 피한다(돌아오도록 방향을 바꾼다).
            _nextAutoDodgeAt = now + 2.5;
            TryDodge(new Vector2(_autoDodgeSide, 0));
            _autoDodgeSide = -_autoDodgeSide;
        }

        if ((tour_ || main_.Options.Fight) && now - autoAttackAt_ >= AutoAttackInterval)
        {
            autoAttackAt_ = now;
            TryAttackNearest();
        }

        if (main_.Options.Reflect)
        {
            TryAutoReflect();
        }

        RefreshReflectLabel();

        TryPickupNearby(now);
        UpdateBotPanel();
        UpdateNpcs(dt);
        UpdateShopDemo();
        hud_.SetResources(myHp_, myMaxHp_, myMp_, myMaxMp_);

        if (unconfirmed_.Count > 0 && now >= unconfirmedUntil_)
        {
            foreach (var stale in unconfirmed_.ToArray())
            {
                OnUnitDisappear(stale);
            }
        }

        // 서버가 격자에 넣는 좌표는 서버가 확인한 좌표다.
        aoi_.Follow(float.IsNaN(serverX_) ? x_ : serverX_, float.IsNaN(serverY_) ? y_ : serverY_);
        combat_.Follow(mine_.Position);
        UpdateCamera(dt);
        // 매 프레임이라 사전을 바로 돌아 할당 없이 센다.
        var sight = new SightCounts(0, 0, loots_.Count, 0);
        foreach (var other in others_.Values)
        {
            sight = sight.Add(other.Kind, other.Zone, zoneId_);
        }
        hud_.Refresh(x_, y_, serverX_, serverY_, rttMs_, sight, tour_);
    }

    public override void _UnhandledInput(InputEvent @event)
    {
        if (@event is InputEventMouseButton { Pressed: true } wheel)
        {
            if (wheel.ButtonIndex == MouseButton.WheelUp)
            {
                Zoom = Mathf.Clamp(Zoom - 0.15f, MinZoom, MaxZoom);
            }
            else if (wheel.ButtonIndex == MouseButton.WheelDown)
            {
                Zoom = Mathf.Clamp(Zoom + 0.15f, MinZoom, MaxZoom);
            }
        }

        // 누름 상태는 이벤트의 버튼 마스크로 본다: 놓기가 UI 에 먹혀도 회전이 붙어 남지 않게.
        if (@event is InputEventMouseMotion drag && (drag.ButtonMask & MouseButtonMask.Right) != 0)
        {
            cameraYaw_ = Mathf.Wrap(cameraYaw_ - (drag.Relative.X * CameraTurnPerPixel), -Mathf.Pi, Mathf.Pi);
        }

        if (@event is InputEventMouseButton { Pressed: true, ButtonIndex: MouseButton.Left } click && !TryClickNpc(click.Position))
        {
            SelectBotAt(click.Position);
        }

        if (@event is not InputEventKey { Pressed: true, Echo: false } key || UiKit.Typing(GetViewport()))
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
                hud_.FocusChat();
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
                TryAttackNearest(3);
                break;
            case Key.Key5:
                UsePotion(mp: false);
                break;
            case Key.Key6:
                UsePotion(mp: true);
                break;
            case Key.I:
                hud_.ToggleBag();
                break;
            case Key.M:
                hud_.ToggleMail();
                break;
            case Key.Escape:
                hud_.CloseWindows();
                break;
            case Key.H:
                _hitFeel.HitStopOn = !_hitFeel.HitStopOn;
                hud_.AddSystemLine(_hitFeel.HitStopOn ? "히트스톱을 켰습니다(내가 때리거나 맞으면 잠깐 멈칫). (H로 끄기)" : "히트스톱을 껐습니다.");
                break;
            case Key.K:
                _hitFeel.ShakeOn = !_hitFeel.ShakeOn;
                hud_.AddSystemLine(_hitFeel.ShakeOn ? "화면 흔들림을 켰습니다. (K로 끄기)" : "화면 흔들림을 껐습니다.");
                break;
            case Key.F2:
                tour_ = !tour_;
                hud_.AddSystemLine(tour_ ? $"자동 순회를 켰습니다. 존 {string.Join("→", TourZones())}을 돕니다. (F2로 끄기)" : "자동 순회를 껐습니다.");
                break;
            case Key.F3:
                aoi_.Visible = !aoi_.Visible;
                hud_.AddSystemLine(aoi_.Visible
                    ? "시야 격자를 켰습니다. 빨강 내 칸, 노랑 Near(틱마다·전투까지), 파랑 Far(위치 200ms마다·죽음·부활만). 카메라가 5x5가 보이게 멀어집니다."
                    : "시야 격자를 껐습니다. 카메라가 가까이 돌아옵니다.");
                break;
            case Key.F4:
                combat_.Visible = !combat_.Visible;
                hud_.AddSystemLine(combat_.Visible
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
                botPanelOn_ = !botPanelOn_;
                hud_.AddSystemLine(botPanelOn_
                    ? "봇 패널을 켰습니다. 고른 봇(클릭), 없으면 가장 가까운 봇의 행동 트리 가지를 보여 줍니다."
                    : "봇 패널을 껐습니다.");
                break;
            case Key.F:
                InteractShop();
                break;
            case Key.P:
                pvp_ = !pvp_;
                hud_.AddSystemLine(pvp_ ? "PvP를 켰습니다. 1·2가 가장 가까운 플레이어도 때립니다(경계 너머 포함). (P로 끄기)" : "PvP를 껐습니다. 몬스터만 때립니다.");
                break;
        }
    }

    public void SendChat(string text)
    {
        if (text.Trim().Length > 0 && main_.Link is { Connected: true } link)
        {
            link.Send(PacketId.C2ZChat, Packets.Chat(text.Trim()));
            hud_.CountSent();
        }
    }

    public void ReturnToLogin() => main_.ShowLogin(string.Empty);

    private static IEnumerable<uint> TourZones() =>
        ZoneLayout.Ids.OrderBy(zone => ZoneLayout.CellOf(zone).Row)
            .ThenBy(zone => ZoneLayout.CellOf(zone).Row % 2 == 0 ? ZoneLayout.CellOf(zone).Column : -ZoneLayout.CellOf(zone).Column);

    private void MoveLocal(float dt)
    {
        dt = MoveCorrection.ClampStepSeconds(dt);
        var direction = Vector2.Zero;
        if (myHp_ <= 0)
        {
            return;   // 쓰러진 동안은 서버도 이동을 받지 않는다
        }

        if (Now < _dodgeLockUntil)
        {
            return;   // 구르는 중·밀린 직후: 서버가 정한 자리에서 다시 걷는다
        }

        if (OfflineDemoDirection() is { } demo)
        {
            direction = demo;
        }
        else if (ShopWalkDirection() is { } toShop)
        {
            direction = toShop;
        }
        else if (tour_)
        {
            // 룻 바로 위에 서면 멈춰서 줍기 결과를 기다린다.
            if (NearestLoot() is { } loot)
            {
                var toLoot = new Vector2(loot.X - x_, loot.Y - y_);
                direction = toLoot.Length() > 1f ? toLoot.Normalized() : Vector2.Zero;
            }
            else
            {
                var (tx, ty) = tourPoints_[tourIndex_];
                var toPoint = new Vector2(tx - x_, ty - y_);
                if (toPoint.Length() < 2f)
                {
                    tourIndex_ = (tourIndex_ + 1) % tourPoints_.Length;
                }

                direction = toPoint.Normalized();
            }
        }
        else if (main_.Options.Goto is { } point && !gotoReached_)
        {
            // --goto: 도착한 뒤에는 손으로 움직일 수 있다.
            var toPoint = new Vector2(point.X - x_, point.Y - y_);
            if (toPoint.Length() <= myClass_.MoveSpeed * dt)
            {
                (x_, y_) = point;   // 딱 맞춰 선다: 넘어가 되돌아오며 떨지 않게
                moveDirty_ = true;
                steppedAt_ = Now;
                gotoReached_ = true;
                return;
            }

            direction = toPoint;
        }
        else if (!UiKit.Typing(GetViewport()))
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

        direction = direction.Normalized() * myClass_.MoveSpeed * dt;
        // 월드 밖 좌표는 맡는 존이 없어 서버가 이동을 처리할 곳을 못 찾는다.
        const float edge = 0.01f;
        x_ = Math.Clamp(x_ + direction.X, edge, ZoneLayout.WorldMaxX - edge);
        y_ = Math.Clamp(y_ + direction.Y, edge, ZoneLayout.WorldMaxY - edge);
        moveDirty_ = true;
        steppedAt_ = Now;
    }

    private float Zoom
    {
        get => aoi_.Visible ? aoiZoom_ : playZoom_;
        set
        {
            if (aoi_.Visible)
            {
                aoiZoom_ = value;
            }
            else
            {
                playZoom_ = value;
            }
        }
    }

    /// <summary>화면 기준 입력(x 오른쪽, y 위쪽)을 카메라가 돈 만큼 돌려 월드 좌표 방향으로.</summary>
    private Vector2 ScreenToGround(Vector2 input)
    {
        // 월드 (x, y) 는 3D (x, 0, -y) 라 3D 세로축 회전 θ 가 월드 평면에서는 같은 θ 반시계 회전이다.
        var (sin, cos) = Mathf.SinCos(cameraYaw_);
        return new Vector2((input.X * cos) - (input.Y * sin), (input.X * sin) + (input.Y * cos));
    }

    private void UpdateCamera(float dt)
    {
        var focus = mine_?.Position ?? ToWorld(ZoneLayout.WorldMaxX / 2, ZoneLayout.WorldMaxY / 2);
        var wanted = focus + (new Vector3(0, 13f, 12f) * Zoom).Rotated(Vector3.Up, cameraYaw_);
        // 목표가 아니라 따라가는 중인 실제 거리로 정해 줌을 바꿀 때 같이 자연스럽게 변한다.
        var markerScale = Mathf.Clamp(camera_.Position.DistanceTo(focus) / 16f, 1f, 2.5f);
        mine_?.SetMarkerScale(markerScale);
        foreach (var other in others_.Values)
        {
            other.View.SetMarkerScale(markerScale);
        }

        camera_.Position = camera_.Position.Lerp(wanted, Mathf.Clamp(dt * 6f, 0f, 1f));
        camera_.LookAt(focus + new Vector3(0, 1f, 0), Vector3.Up);
        camera_.Position += camera_.Basis * _hitFeel.ShakeOffset();   // 바라보는 방향을 정한 뒤 화면 평면으로 흔든다
    }

    private string BuildSummary() =>
        $"class={myClass_.Key} maxHp={myMaxHp_} level={myLevel_.Level} exp={myLevel_.Exp} expGained={expGained_} levelUps={levelUps_} zones={string.Join(">", zonesVisited_)} handoffs={handoffs_} othersSeen={othersSeen_.Count} " +
        $"chats={chatsReceived_} rttMs={rttMs_:F1} serverConfirmed={(!float.IsNaN(serverX_)).ToString().ToLowerInvariant()} " +
        $"monstersSeen={monstersSeen_.Count} ghostsSeen={ghostsSeen_.Count} attacks={attacksSent_} hits={hits_} hitsAcross={hitsAcross_} kills={kills_} deaths={deaths_} " +
        $"rejected={string.Join(",", rejected_.Select(pair => $"{RejectName(pair.Key)}:{pair.Value}"))} " +
        $"moveCorrected={moveCorrection_.Describe()} " +
        $"lootsSeen={lootsSeen_} pickups={pickupsSent_} pickedGold={pickedGold_} pickedItems={pickedItems_} grantedGold={grantedGold_} grantedItems={grantedItems_} " +
        $"reflectKills={reflectKills_} knockbacks={_knockbacks} knockedMe={_knockedMe} dodges={_dodges} dodgedHits={_dodgedHits} gold={gold_} " +
        $"bag={bag_.Describe()} " +
        $"pickupRejected={string.Join(",", pickupRejected_.Select(pair => $"{pair.Key}:{pair.Value}"))} " +
        $"skillNotifies={skillNotifies_} myCastsCanceled={myCastsCanceled_} othersAttacks={othersAttacks_} warned={warnedAttacks_} " +
        $"leadMs={(warnedAttacks_ > 0 ? leadSumMs_ / warnedAttacks_ : 0):F0} {_prediction.Describe()} {BotSummary()} {ShopSummary()}";

    // 요약 줄의 이름이라 바꾸지 않는다(CLAUDE.md 클라이언트 자동 확인의 rejected=이유:수).
    private static string RejectName(byte reason) => reason switch
    {
        (byte)AttackReject.UnknownSkill => "skill",
        (byte)AttackReject.AttackerDead => "attackerDead",
        (byte)AttackReject.NoTarget => "noTarget",
        (byte)AttackReject.TargetDead => "targetDead",
        (byte)AttackReject.OutOfRange => "range",
        (byte)AttackReject.Cooldown => "cooldown",
        (byte)AttackReject.Casting => "casting",
        (byte)AttackReject.NotEnoughMp => "mp",
        _ => $"#{reason}",
    };

    /// <summary>서버 y 가 클수록 화면 안쪽(-Z)이다.</summary>
    public static Vector3 ToWorld(float x, float y) => new(x * WorldScale, 0, -y * WorldScale);

    // ---- 바닥 ----

    private static void BuildGround(Node3D world, ModelLibrary models)
    {
        var width = ZoneLayout.WorldMaxX * WorldScale;
        var depth = ZoneLayout.WorldMaxY * WorldScale;
        var size = ZoneLayout.ZoneSize * WorldScale;

        world.AddChild(new MeshInstance3D
        {
            Mesh = new PlaneMesh { Size = new Vector2(width * 4, depth * 4) },
            MaterialOverride = new StandardMaterial3D { AlbedoColor = new Color("#2f3b2c"), Roughness = 1 },
            Position = new Vector3(width / 2, -0.02f, -depth / 2),
        });

        foreach (var zoneId in ZoneLayout.Ids)
        {
            var (cx, cy) = ZoneLayout.CenterOf(zoneId);
            var center = ToWorld(cx, cy);
            world.AddChild(new MeshInstance3D
            {
                Mesh = new PlaneMesh { Size = new Vector2(size, size) },
                MaterialOverride = new StandardMaterial3D { AlbedoColor = new Color(ZoneLayout.GroundOf(zoneId)), Roughness = 1 },
                Position = center,
            });

            world.AddChild(FloorText(ZoneLayout.NameOf(zoneId), 140, center + new Vector3(0, 0.02f, 3.5f)));
            world.AddChild(FloorText($"ZONE {zoneId} · {ZoneLayout.ProcessOf(zoneId)}", 56, center + new Vector3(0, 0.02f, 6f)));
        }

        // 경계선 색: 같은 프로세스 안 핸드오프(Info)와 프로세스 사이 핸드오프(Accent). 기본 배치는 zones.csv server 열.
        var sameProcess = new StandardMaterial3D
        {
            AlbedoColor = UiKit.Info,
            EmissionEnabled = true,
            Emission = UiKit.Info,
            EmissionEnergyMultiplier = 0.8f,
        };
        var crossProcess = new StandardMaterial3D
        {
            AlbedoColor = UiKit.Accent,
            EmissionEnabled = true,
            Emission = UiKit.Accent,
            EmissionEnergyMultiplier = 0.8f,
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
                    var material = ZoneLayout.SameProcess(zoneId, east) ? sameProcess : crossProcess;
                    world.AddChild(Strip(new Vector3(minX + size, 0.01f, -(minY + (size / 2))), new Vector3(0.25f, 0.04f, size), material));
                }

                // 행 0 이 위쪽(y 가 큰 쪽)이라 다음 행은 이 존의 아래(minY) 변에 닿는다.
                if (ZoneLayout.IdAt(column, row + 1) is var south and not 0)
                {
                    var material = ZoneLayout.SameProcess(zoneId, south) ? sameProcess : crossProcess;
                    world.AddChild(Strip(new Vector3(minX + (size / 2), 0.01f, -minY), new Vector3(size, 0.04f, 0.25f), material));
                }
            }
        }

        var fence = new StandardMaterial3D { AlbedoColor = new Color("#5a4a3a"), Roughness = 0.9f };
        world.AddChild(Strip(new Vector3(width / 2, 0.3f, 0), new Vector3(width, 0.6f, 0.3f), fence));
        world.AddChild(Strip(new Vector3(width / 2, 0.3f, -depth), new Vector3(width, 0.6f, 0.3f), fence));
        world.AddChild(Strip(new Vector3(0, 0.3f, -depth / 2), new Vector3(0.3f, 0.6f, depth), fence));
        world.AddChild(Strip(new Vector3(width, 0.3f, -depth / 2), new Vector3(0.3f, 0.6f, depth), fence));

        AddProps(world, models);
        AddTrees(world, models, width, depth);
    }

    private static Label3D FloorText(string text, int size, Vector3 position) => new()
    {
        Text = text,
        Font = UiKit.Font,
        FontSize = size,
        PixelSize = 0.02f,
        Modulate = new Color(1, 1, 1, 0.25f),
        OutlineSize = 0,
        RotationDegrees = new Vector3(-90, 0, 0),
        Position = position,
        DoubleSided = false,
    };

    private static MeshInstance3D Strip(Vector3 position, Vector3 size, Material material) => new()
    {
        Mesh = new BoxMesh { Size = size },
        MaterialOverride = material,
        Position = position,
    };

    private static readonly string[] TallTrees = ["tree_pine", "tree_pine", "tree_oak", "tree_birch"];

    /// <summary>자리는 Shared/Data/props.csv(Tools/ZoneLayout/build-layout.mjs 가 무리 자리와 같이 만든다).</summary>
    private static void AddProps(Node3D world, ModelLibrary models)
    {
        foreach (var placement in GameData.Instance.PropTable.All)
        {
            var prop = models.CreateProp(placement.Model);
            prop.Position = ToWorld(ZoneLayout.MinXOf(placement.Zone) + placement.X, ZoneLayout.MinYOf(placement.Zone) + placement.Y);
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
            for (var distance = (float)random.NextDouble() * spacing; distance < length; distance += spacing * (0.7f + ((float)random.NextDouble() * 0.6f)))
            {
                Put(TallTrees[random.Next(TallTrees.Length)], from + (along * distance) + (outward * (3f + ((float)random.NextDouble() * 7f))));
            }
        }

        Edge(Vector3.Zero, Vector3.Right, Vector3.Back, width);                                   // 아래(화면 앞)
        Edge(new Vector3(0, 0, -depth), Vector3.Right, Vector3.Forward, width);                   // 위(화면 안쪽)
        Edge(Vector3.Zero, Vector3.Forward, Vector3.Left, depth);                                 // 왼쪽
        Edge(new Vector3(width, 0, 0), Vector3.Forward, Vector3.Right, depth);                    // 오른쪽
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
        public int Hp { get; private set; }
        public int MaxHp { get; private set; }

        /// <summary>내 존과 다르면 옆 존이 넘겨 준 고스트다.</summary>
        public uint Zone { get; private set; }

        private string zoneTag_ = string.Empty;
        private string levelTag_ = string.Empty;

        public void SetLevel(byte level) => levelTag_ = LevelTag(level);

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

        public void SetHp(int hp, int maxHp)
        {
            (Hp, MaxHp) = (hp, maxHp);
            var botLine = BotDisplay.HeadLine(BotKind, BotState);
            var top = botLine.Length > 0 ? $"{botLine}\n" : string.Empty;
            View.DisplayName = hp > 0 ? $"{top}{zoneTag_}{Name}{levelTag_}  HP {hp}/{maxHp}" : $"{top}{zoneTag_}{Name}{levelTag_}  (쓰러짐)";
            View.SetFade(hp > 0 ? 1f : 0.35f);
            View.SetHp(hp, maxHp);
        }

        public void SetZone(uint zone, uint myZone)
        {
            Zone = zone;
            var tag = zone == myZone ? string.Empty : $"[존 {zone}] ";
            if (tag != zoneTag_)
            {
                zoneTag_ = tag;
                SetHp(Hp, MaxHp);
            }
        }
    }
}
