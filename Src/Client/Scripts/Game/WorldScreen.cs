using System.Diagnostics;
using GameClient.Net;
using GameClient.Ui;
using Godot;

namespace GameClient.Game;

/// <summary>
/// 존 격자 위를 걸어 다니며 서버를 확인하는 화면.
///
/// <para>
/// 확인하는 것: ① 이동(<c>C2ZMove</c>)이 존을 거쳐 <c>Z2CMoveNotify</c>로 돌아오는지(HUD의 "서버 확인 좌표"),
/// ② 존 경계를 넘으면 핸드오프가 일어나 <c>Z2CEnterZoneNotify</c>가 새 존 번호로 오는지,
/// ③ 시야(AOI) 안의 다른 플레이어와 몬스터가 보이는지(<c>Z2CUnitAppear</c>/<c>Z2CUnitDisappear</c>), ④ 같은 존 채팅이 오가는지,
/// ⑤ 기술(키 1·2·3, 직업마다 skills.csv 기술 세 개)이 서버 판정을 거쳐 <c>Z2CAttackNotify</c>로 돌아오는지, 시전·투사체가
/// <c>Z2CSkillNotify</c>로 미리 보이는지(바닥 예고·날아가는 구, <see cref="SkillEffects"/>).
/// </para>
///
/// <para>
/// 누가 보이는지는 서버가 정한다. 출현 통지로 만들고 사라짐 통지로 지우며, 모르는 유닛의 이동 통지는 버린다.
/// 입장 통지를 받으면 시야를 비운다(서버가 그 뒤에 둘레 전원을 출현 통지로 다시 보낸다).
/// 서 있어도 1초마다 좌표를 다시 보내는 것은 HUD의 "서버 확인 좌표"를 살아 있게 하려는 것이다.
/// 자동 순회(<c>--tour</c>, F2) 중에는 사거리 안의 가장 가까운 몬스터를 자동으로 때린다.
/// </para>
/// </summary>
public partial class WorldScreen : Node, IPacketScreen
{
    /// <summary>서버 좌표 1 = 0.25m. 존 한 변(100)이 25m가 된다.</summary>
    private const float WorldScale = 0.25f;

    private const double MoveSendInterval = 0.05;    // 이동 패킷 최대 주기
    private const double HeartbeatInterval = 1.0;    // 서 있어도 좌표를 다시 알리는 주기
    private const double PingInterval = 1.0;
    private const double AutoAttackInterval = 0.2;   // 자동 공격이 대상을 다시 고르는 주기
    private const float ReflectNear = 10f;            // --reflect: 몬스터가 이 거리 안에 오면 반사 처치를 켠다(사냥터 몹 어그로 10~12 안)
    private const double StandStillBeforeCast = 0.15; // 자동 공격이 시전 기술을 쓰기 전에 서 있어야 하는 시간(서버 틱 50ms x 3)
    private const double PickupRetryInterval = 0.5;  // 같은 룻에 줍기를 다시 보내기까지(결과를 기다리는 동안)
    private const float LootDetourRange = 25f;       // 자동 순회가 길을 벗어나 주우러 가는 거리
    private const double ViewRefreshGrace = 0.5;     // 존이 바뀐 뒤 새 존이 다시 보내 주기를 기다리는 시간(그 뒤 안 온 것은 지운다)
    private const float CharacterHeight = 1.7f;

    private static readonly Color[] ZoneColors =
        [new("#5e8f57"), new("#7a9a4f"), new("#4d8a74"), new("#6c8a5a")];


    private readonly Main main_;
    private readonly LoginInfo login_;
    private readonly ClassSpec myClass_;   // 내 직업(classes.csv): 최대 HP·이동 속도(단위/초)·기술(skills.csv)·모델
    private readonly Dictionary<long, Remote> others_ = [];
    private readonly Dictionary<long, (LootView View, float X, float Y, ItemType Type)> loots_ = [];
    private readonly Dictionary<long, double> pickupSentAt_ = [];
    private readonly Dictionary<long, (ItemType Type, int Count)> bag_ = [];   // itemId -> 묶음(입장 스냅샷 + 태스크)
    private readonly Dictionary<long, Packets.MailInfo> mails_ = [];          // mailId -> 우편(입장 스냅샷 + 태스크)
    private int mailsCutAtEnter_;
    private bool snapshotSeen_;                                              // 입장 스냅샷이 프레임에 못 실은 통 수
    private readonly SortedDictionary<int, int> pickupRejected_ = [];
    private readonly HashSet<long> othersSeen_ = [];
    private readonly HashSet<long> monstersSeen_ = [];
    private readonly HashSet<long> ghostsSeen_ = [];   // 내 존이 아닌 곳(경계 너머)에 있을 때 본 유닛
    private readonly HashSet<long> unconfirmed_ = [];  // 존이 바뀐 뒤 새 존이 아직 다시 보내 주지 않은 유닛
    private double unconfirmedUntil_;
    private readonly double[] skillReadyAt_ = new double[ClassTable.MaxSkills];   // 기술 칸(키 1·2·3·4)마다 다시 쓸 수 있는 시각
    private readonly CastLock cast_ = new();   // 내 시전이 끝나는 시각(서버 통지로 맞추고, 거절되면 푼다). 그 전엔 다른 기술을 보내지 않는다(서버가 Casting 으로 거절)
    private readonly SelfSkillCooldown selfSkill_ = new();   // 반사 처치의 예상 쿨다운(서버가 거절하면 되돌린다)
    private double steppedAt_ = -10;   // 마지막으로 내 위치를 옮긴 시각. 막 멈춘 직후엔 마지막 이동이 서버 틱에 아직 안 들어갔다

    // 화면 동기 측정: 다른 유닛의 공격 결과(Z2CAttackNotify)가 오기 전에 그 공격의 시전·투사체 통지를 먼저 받았나, 얼마나 먼저였나.
    // 예고 하나는 공격 한 번에만 짝짓는다(범위 기술은 한 시전에 결과가 여럿 온다 -- SkillWarnings).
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
    private bool pvp_;   // P: 다른 플레이어도 공격 대상에 넣는다
    private CharacterView? mine_;
    private Hud hud_ = null!;

    private bool entered_;
    private long myId_;
    private int myHp_;   // 생성자가 직업·레벨의 최대 HP 로 채운다
    private int myMaxHp_;   // 직업 HP x 레벨 hp_pct(서버와 같은 셈). 레벨 업 통지가 오면 서버 값으로 덮는다
    private Packets.LevelInfo myLevel_;   // 로그인 결과 -> 입장 스냅샷 -> 처치 경험치 태스크(LevelUpdate)
    private int levelUps_;
    private long expGained_;   // 이번 접속에서 받은 경험치(최대 레벨에서 버려진 양은 빠진다)
    private double autoAttackAt_;
    private int attacksSent_;
    private int hits_;
    private int hitsAcross_;   // 내가 맞힌 것 중 서버가 경계 너머(다른 존) 대상으로 판정한 것
    private int kills_;
    private int deaths_;
    private readonly SortedDictionary<byte, int> rejected_ = [];
    private uint zoneId_;
    private float x_, y_;
    private float serverX_ = float.NaN, serverY_ = float.NaN;
    private bool moveDirty_;
    private double moveSentAt_ = -10;
    private double pingSentAt_ = -10;
    private double rttMs_ = -1;
    // 카메라 거리 배율(휠). 두 가지를 따로 기억한다: 평소는 가까이(캐릭터·전투가 잘 보이게, Near 3x3 정도),
    // F3 시야 보기는 Far 5x5(약 31m)가 화면에 다 들어오는 거리. 멀어질수록 발밑 고리·이름표를 키운다(SetMarkerScale).
    private const float MinZoom = 0.4f;
    private const float MaxZoom = 4f;
    private float playZoom_ = 0.9f;
    private float aoiZoom_ = 2.2f;
    private bool tour_;
    private bool gotoReached_;
    private int tourIndex_;

    // 자동 순회 경로. zones.csv 의 실제 배치에서 만든다(존 수·번호를 가정하지 않는다) -- 격자를 줄마다 지그재그로(지금 배치면 1→2→4→3).
    // 존 가운데에서 한 칸(25)씩 비킨 점이라 몬스터 줄(존을 4x4로 나눈 칸 가운데) 위를 지나며 싸운다.
    // 작은 존(한 변 25·50)에서는 비키는 거리를 한 변의 1/4 로 줄여 목표가 존 안에 있게 한다(밖이면 닿지 못해 순회가 멈춘다).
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
    private int grantedGold_;    // 처치 즉시 지급(서버가 먼저 보낸 작업 결과, requestPacketId 0)으로 들어온 골드 횟수
    private int grantedItems_;   // 같은 길로 들어온 아이템 횟수
    private int reflectKills_;   // 반사 처치로 쓰러뜨린 몬스터 수
    private double reflectUntil_;   // 반사 처치가 켜져 있는 끝 시각(Now 기준, 서버 EffectStart 통지의 지속)
    private int reflectShownSeconds_ = -1;   // 머리 위 이름표에 마지막으로 적은 남은 초(바뀔 때만 다시 쓴다)
    private long gold_ = -1;   // 서버가 처음 알려 주기 전엔 모른다

    public WorldScreen(Main main, LoginInfo login)
    {
        main_ = main;
        login_ = login;
        myClass_ = ClassOf((byte)login.Class) ?? GameData.Instance.Get<ClassSpec>((uint)CharacterClass.Knight)!.Value;
        myLevel_ = login.Level;
        myMaxHp_ = MaxHpFor(myLevel_);
        myHp_ = myMaxHp_;
        tour_ = main.Options.Tour;
        pvp_ = main.Options.Pvp;
    }

    private double Now => clock_.Elapsed.TotalSeconds;

    /// <summary>미니맵·HUD가 읽는 값.</summary>
    public (float X, float Y) MyPosition => (x_, y_);
    public bool Entered => entered_;
    public uint ZoneId => zoneId_;
    /// <summary>미니맵의 다른 플레이어(몬스터는 3D 화면에만).</summary>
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
        actors_ = new Node3D();
        world.AddChild(actors_);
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
                        ((attack.AttackerAt.X, attack.AttackerAt.Y), (attack.TargetAt.X, attack.TargetAt.Y)));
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
                    // 미리 막아 둔 시전 기술이 거절되면 CastStart 가 오지 않는다 -- 시전 중 표시를 푼다.
                    cast_.OnRejected(refusedSkill);
                    if (selfSkill_.OnRejected(refusedSkill, reason, Now) is { } restore)
                    {
                        skillReadyAt_[restore.Slot] = restore.ReadyAt;   // 서버가 쓰지 않은 쿨다운을 되돌리거나(Cooldown 이면 잠시 뒤 다시)
                    }
                    else if (AttackCooldown.OnRejected(myClass_.Skills, skillReadyAt_, refusedSkill, reason, Now) is { } retry)
                    {
                        skillReadyAt_[retry.Slot] = retry.ReadyAt;   // 일반 기술의 Cooldown 거절은 잠시 뒤 다시(지연 차이, 3차 리뷰 C1-01)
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
        reflectUntil_ = 0;   // 반사 처치는 존을 옮기면 꺼진다(서버의 새 존이 새로 만든 플레이어)
        zonesVisited_.Add(zoneId);

        if (!entered_)
        {
            // 서버는 입장 존의 한가운데에 세운다(World의 ZoneLinkRegistry::FindEntryPoint).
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

        // 입장 통지 뒤에 새 존이 둘레 전원을 출현 통지로 다시 보낸다. 여기서 시야를 지우면 경계를 넘을 때마다 화면이 한 번
        // 비었다 채워진다(깜빡임). 그래서 지우지 않고 "다시 확인할 것"으로만 표시하고, 잠시 안에 출현 통지로 다시 오지 않은
        // 것만 지운다(새 존에서는 안 보이는 것이다). 경계 너머가 고스트로 보이면 대부분은 그대로 이어진다.
        unconfirmed_.Clear();
        unconfirmed_.UnionWith(others_.Keys);
        unconfirmed_.UnionWith(loots_.Keys);
        unconfirmedUntil_ = Now + ViewRefreshGrace;
        pickupSentAt_.Clear();
        foreach (var other in others_.Values)
        {
            other.SetZone(ZoneLayout.ZoneIdOf(other.X, other.Y), zoneId_);
        }

        // 새 존은 내 좌표를 모른다. 바로 알려 그 존 사람들 화면에 내가 나타나게 한다.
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

        // 모르는 유닛(출현 통지 전이거나 이미 사라진 것)의 이동은 버린다. 누가 보이는지는 서버가 정한다.
        if (others_.TryGetValue(mover, out var other))
        {
            other.X = x;
            other.Y = y;
            other.View.MoveTo(ToWorld(x, y));
            other.SetZone(ZoneLayout.ZoneIdOf(x, y), zoneId_);
        }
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
                var type = (ItemType)unit.Variant;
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
            var look = GameData.Instance.Get<MonsterLook>(unit.Variant) ?? MonsterLook.Unknown(unit.Variant);   // monsters.csv 의 이름·모델·키
            var height = monster ? look.Height : CharacterHeight;
            // 플레이어의 variant 는 직업(classes.csv id). 모르는 직업이면(옛 서버) 예전처럼 id 로 모델을 고른다.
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
        other.SetLevel(unit.Level);   // 플레이어만 1 이상(몬스터·옛 서버는 0 = 표시 안 함)
        other.SetHp(unit.Hp, unit.MaxHp);

        // 내 존 밖이면 옆 존이 넘겨 준 고스트다(서버 ghost.route).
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
            // 누가 주웠는지는 통지에 없다. 줍는 거리 안의 가장 가까운 플레이어 쪽으로 날리고, 아무도 없으면 시간이 지난 것이다.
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

    /// <summary>룻 자리에서 줍는 거리(조금 여유를 둔다) 안의 가장 가까운 산 플레이어(나 포함). 없으면 null.</summary>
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
    /// UnitOfWork 결과. 서버가 적용한 변경(태스크)을 그대로 내 상태에 적용한다 -- 골드는 새 잔액으로 덮고,
    /// 아이템은 새 묶음이면 추가, 개수 변경이면 그 묶음의 개수를 덮는다. 실패면 오류 코드만 온다.
    /// 요청 번호 0 은 서버가 먼저 한 작업이다 -- 골드·아이템이면 처치 즉시 지급(내가 쓰러뜨린 몬스터의 룻, Docs/farming.html).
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
                        mine_?.ShowGain($"+{gained} G", LootView.ColorOf(ItemType.None));
                        FlyIntoBag(ItemType.None);
                    }

                    break;

                case TaskKinds.ItemAdd when TaskKinds.TryReadItemAdd(task, out var stack, out _):
                    bag_[stack.ItemId] = (stack.ItemType, stack.Count);
                    OnItemPicked(pickup, granted, stack.ItemType);
                    break;

                case TaskKinds.ItemCount when TaskKinds.TryReadItemCount(task, out var stack, out _):
                    bag_[stack.ItemId] = (stack.ItemType, stack.Count);
                    OnItemPicked(pickup, granted, stack.ItemType);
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

    /// <summary>입장 스냅샷: 가진 것을 통째로 덮는다(존을 옮길 때마다 다시 온다).</summary>
    private void OnSnapshot(Packets.LevelInfo level, long gold, List<Packets.ItemStack> items, int totalMails, List<Packets.MailInfo> mails)
    {
        myLevel_ = level;
        myMaxHp_ = MaxHpFor(level);
        hud_.SetLevel(myLevel_, leveledUp: false);
        if (mine_ is not null)
        {
            mine_.DisplayName = MyLabel();
            mine_.SetHp(myHp_, myMaxHp_);
        }

        gold_ = gold;
        hud_.SetGold(gold_, 0);
        bag_.Clear();
        foreach (var stack in items)
        {
            bag_[stack.ItemId] = (stack.ItemType, stack.Count);
        }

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
        hud_.SetBag([.. bag_.OrderBy(pair => pair.Key).Select(pair => new Packets.ItemStack(pair.Key, pair.Value.Type, pair.Value.Count))]);
        hud_.SetMails([.. mails_.Values.OrderByDescending(mail => mail.MailId)], mailsCutAtEnter_);
    }

    /// <summary>내 캐릭터 머리 근처의 화면 좌표에서 가방 아이콘으로 표식을 날린다.</summary>
    private void FlyIntoBag(ItemType type)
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

    /// <summary>확인용(<c>--send-mail=N</c>): 서버 우편 추가 요청으로 나에게 N통. 결과는 MailAdd 태스크로 돌아와 우편함에 들어간다.</summary>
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

    private void OnItemPicked(bool pickup, bool granted, ItemType type)
    {
        if (!pickup && !granted)
        {
            return;
        }

        pickedItems_ += pickup ? 1 : 0;
        grantedItems_ += granted ? 1 : 0;
        var total = bag_.Values.Where(stack => stack.Type == type).Sum(stack => stack.Count);
        hud_.AddSystemLine($"{LootView.NameOf(type)} 획득 (이번 접속 {total}개)");
        mine_?.ShowGain($"+{LootView.NameOf(type)}", LootView.ColorOf(type).Lightened(0.2f));
        FlyIntoBag(type);
    }

    /// <summary>
    /// 줍는 거리 안의 룻에 줍기를 보낸다. 한 명만 받는지는 서버가 정한다 -- 거절되면 결과로 오고, 주워지면 사라짐 통지가 온다.
    /// 결과를 기다리는 동안 같은 룻에 다시 보내지 않는다.
    /// </summary>
    private void TryPickupNearby(double now)
    {
        if (myHp_ <= 0 || main_.Link is not { Connected: true } link)
        {
            return;
        }

        // 서버 판정 거리보다 조금 안쪽에서만 보낸다(좌표가 서버에 닿기 전이면 거리 밖으로 거절된다).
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

    /// <summary>자동 순회 중 가까운 룻이 있으면 그쪽으로 간다. 없으면 null.</summary>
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

    /// <summary>시전 시작·취소, 투사체 출발. 바닥 예고와 투사체를 그리고, 다른 유닛 것이면 화면 동기 측정에 적어 둔다.</summary>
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
                // 자기 효과(반사 처치)가 켜졌다. 내 것만 머리 위 이름표에 남은 초를 붙인다(예고·투사체가 없어 화면 동기 측정에서 뺀다).
                if (mine)
                {
                    if (selfSkill_.OnEffectStart(notify.Skill, Now) is { } confirmed)
                    {
                        skillReadyAt_[confirmed.Slot] = confirmed.ReadyAt;   // 쿨다운은 받은 시각부터(서버보다 먼저 끝나지 않게, 2차 리뷰 C1-03)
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

    private void OnAttack(long attacker, long target, int damage, int targetHp, byte skill,
                          ((float X, float Y) From, (float X, float Y) To)? server)
    {
        // 화면 동기 측정: 다른 유닛의 공격 결과마다, 그 공격의 예고(시전·투사체 통지)를 먼저 받았으면 그만큼 미리 본 것이다.
        if (attacker != myId_)
        {
            othersAttacks_++;
            if (warnings_.OnResult(attacker, skill, target, Now) is { } lead)
            {
                warnedAttacks_++;
                leadSumMs_ += lead * 1000;
            }
        }

        // 모습: 때린 쪽은 대상을 보고 공격, 맞은 쪽은 피해 숫자와 움찔(0이면 SetHp가 쓰러뜨린다).
        var attackerView = ViewOf(attacker);
        var targetView = ViewOf(target);
        if (attackerView is not null)
        {
            if (targetView is not null)
            {
                attackerView.FaceTowards(targetView.Position);
            }

            attackerView.PlayAttack();
        }

        targetView?.PlayHit(damage, mine: target == myId_);

        // 바닥에: 화면의 두 캐릭터 사이(흰 선)와 서버가 판정에 쓴 두 위치(초록). 어긋난 만큼이 화면과 서버의 차이다.
        var skillSpec = GameData.Instance.Get<SkillSpec>(skill);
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

            // 서버가 판정에 쓴 두 위치가 다른 존이면 경계 너머 타격이다(서버가 고스트로 판정해 그 존에 넘겼다).
            var across = server is { } judgedAt && ZoneLayout.ZoneIdOf(judgedAt.To.X, judgedAt.To.Y) != ZoneLayout.ZoneIdOf(judgedAt.From.X, judgedAt.From.Y);
            if (across)
            {
                hitsAcross_++;
            }

            // 손으로 때릴 때만 알린다(자동 순회 중엔 줄이 너무 많다).
            // 서버가 판정에 쓴 거리와 사거리도 같이 적는다. 경계 너머(다른 존) 대상이면 여유가 더해진다.
            if (!tour_)
            {
                var who = others_.GetValueOrDefault(target) is { Kind: UnitKind.Player } ? "플레이어" : "몬스터";
                var judged = string.Empty;
                if (server is { } s && skillSpec is not { IsSelf: true })   // 반사 처치는 사거리가 없다(때린 몬스터를 되받는다)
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
        else if (target == myId_ && !(damage == 0 && Now < reflectUntil_))   // 반사로 막은 타격(0)은 처치 줄이 따로 나온다
        {
            hud_.AddSystemLine($"{damage} 피해를 받았습니다 (HP {targetHp})");
        }

        if (target == myId_)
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
        else if (others_.TryGetValue(target, out var other))
        {
            other.SetHp(targetHp, other.MaxHp);
        }
    }

    private void OnRespawn(long unitId, float x, float y, int hp)
    {
        if (unitId == myId_)
        {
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

    private string MyLabel() => $"{login_.Name}{ClassTag(myClass_)}{LevelTag(myLevel_.Level)}  HP {myHp_}{ReflectTag()}";

    /// <summary>머리 위 이름표의 " Lv 3"(Docs/levels.html: "이름 [직업] Lv N"). 0(몬스터·옛 서버)이면 빈 문자열.</summary>
    private static string LevelTag(byte level) => level > 0 ? $" Lv {level}" : string.Empty;

    /// <summary>직업 HP 에 레벨의 hp_pct 를 곱한 최대 HP(서버 LevelSpec::ScaleHp 와 같은 셈: 버림, 1 이상). 표에 없는 레벨은 마지막 줄.</summary>
    private int MaxHpFor(Packets.LevelInfo level)
    {
        var levels = GameData.Levels;
        var spec = levels.Rows.TryGetValue(level.Level, out var row) ? row : levels.All[^1];
        return Math.Max(1, (int)((long)myClass_.MaxHp * spec.HpPct / 100));
    }

    /// <summary>
    /// 처치 경험치(요청 번호 0 작업의 LevelUpdate 태스크): 새 레벨·경험치로 덮는다. 레벨 업 표시(최대 HP·이름표·알림)는 같은 일 뒤에 오는
    /// <see cref="PacketId.Z2CLevelUpNotify"/>가 한다 -- 태스크는 숫자의 정답, 통지는 둘레 표시용.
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

    /// <summary>레벨 업 통지: 나면 최대 HP·이름표·알림, 남이면 그 사람 이름표의 레벨과 HP.</summary>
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

    /// <summary>반사 처치가 켜져 있으면 이름표 끝에 붙는 " [반사 12]"(남은 초, 올림). 꺼져 있으면 빈 문자열.</summary>
    private string ReflectTag() => ReflectSecondsLeft() is > 0 and var left ? $"  [반사 {left}]" : string.Empty;

    private int ReflectSecondsLeft() => (int)Math.Ceiling(Math.Max(0, reflectUntil_ - Now));

    /// <summary>남은 초가 바뀌었을 때만 이름표를 다시 쓴다(프레임마다 글자를 바꾸지 않게).</summary>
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

    /// <summary>머리 위 이름 옆의 직업 표시(" [기사]"). 모르면 빈 문자열.</summary>
    private static string ClassTag(ClassSpec? spec) => spec is { } known ? $" [{known.Name}]" : string.Empty;

    /// <summary>"1 베기 · 2 휩쓸기 · 3 관통 찌르기 · 4 반사 처치".</summary>
    private string SkillKeys() => string.Join(" · ", myClass_.Skills.Select((skill, index) => $"{index + 1} {skill.Name}"));

    /// <summary>
    /// 사거리 안의 가장 가까운 산 몬스터에게 내 직업의 기술을 보낸다. 판정은 서버가 한다 -- 여기서 거르는 것은 사거리 밖·쿨다운 중·
    /// 시전 중처럼 보내 봐야 거절될 것뿐이다. <paramref name="slot"/>이 있으면 그 칸(키 1·2·3·4)만, 없으면(자동 공격) 쓸 수 있는 것 중
    /// 뒤 칸부터(큰 기술 먼저) 고른다. 걷는 중엔 시전 없는 기술만 쓴다(움직이면 서버가 시전을 취소한다). 자기 효과(반사 처치)는
    /// 대상이 필요 없어 키로 누를 때(<see cref="TryUseSelfSkill"/>)와 <c>--reflect</c>(<see cref="TryAutoReflect"/>)만 쓴다.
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

        // 경계 너머(다른 존) 대상도 때린다 -- 서버가 고스트 위치로 판정해 그 존에 넘긴다(Docs/zone-boundary-combat.html).
        // 다른 존 대상은 서버가 사거리에 여유를 더하므로 여기서도 같이 더해 거른다. 플레이어는 PvP(P)를 켰을 때만.
        // 기술마다 "사거리 + 대상별 여유" 안의 후보 중 가장 가까운 것을 고른다 -- 가장 가까운 하나만 보면, 그것이 사거리 밖일 때
        // 조금 더 멀지만 여유 덕에 닿는 다른 존 대상을 놓친다(리뷰 R2).
        var candidates = others_
            .Where(pair => pair.Value.Hp > 0 && (pair.Value.Kind == UnitKind.Monster || (pvp_ && pair.Value.Kind == UnitKind.Player)))
            .Select(pair => (pair.Key, pair.Value.Kind,
                Distance: MathF.Sqrt(((pair.Value.X - x_) * (pair.Value.X - x_)) + ((pair.Value.Y - y_) * (pair.Value.Y - y_))),
                Slack: ZoneLayout.ZoneIdOf(pair.Value.X, pair.Value.Y) == zoneId_ ? 0f : Skills.GhostRangeSlack))
            .OrderBy(candidate => candidate.Distance)
            .ToList();
        var nearest = candidates.FirstOrDefault();
        // 키로 누른 공격(slot 이 있다)은 안 나간 이유를 알린다. 자동 공격은 조용히 다음 기회를 기다린다.
        if (nearest.Key == 0)
        {
            if (manual)
            {
                hud_.AddSystemLine(pvp_ ? "보이는 대상이 없습니다." : "보이는 몬스터가 없습니다. (P: 플레이어도 대상에)");
            }

            return;
        }

        // 자동 공격은 걷는 중(순회, --goto 로 가는 길)엔 시전 없는 기술만 -- 걸으면 서버가 시전을 취소한다.
        // 막 멈춘 직후(StandStillBeforeCast 안)도 걷는 것으로 본다 -- 마지막 이동 요청이 다음 서버 틱에 들어가 시전이 취소된다.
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

            link.Send(PacketId.C2ZAttack, Packets.Attack(skill.NeedsTarget ? target.Key : 0, skill.Id));
            hud_.CountSent();
            skillReadyAt_[index] = AttackCooldown.OnSent(Now, skill.Cooldown);
            // 서버 시전 통지가 오기 전에도 다른 기술을 보내지 않게 미리 막아 둔다(통지가 오면 그 값으로 맞추고, 거절되면 푼다).
            cast_.OnSent(skill, Now);
            attacksSent_++;
            return;
        }
    }

    /// <summary>자기 효과 기술(반사 처치)을 켠다. 대상이 없다(서버는 대상 0 을 받는다). 결과는 EffectStart 통지로 온다. 시전 중엔 보내지 않는다.</summary>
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

        link.Send(PacketId.C2ZAttack, Packets.Attack(0, skill.Id));
        hud_.CountSent();
        // 미리 쿨다운을 건다. 서버가 거절하면(Z2CAttackRejected) selfSkill_ 이 보내기 전 값으로 되돌린다(리뷰 R4·C1-04).
        skillReadyAt_[index] = selfSkill_.OnSent(skill.Id, index, skillReadyAt_[index], Now, skill.Cooldown);
        attacksSent_++;
    }

    /// <summary><c>--reflect</c>: 반사 처치가 꺼져 있고 쓸 수 있으며 몬스터가 <see cref="ReflectNear"/> 안에 있으면 켠다.</summary>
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

        // 줍기는 손으로 움직일 때도 저절로 한다(룻 위로 걸어가면 줍는다).
        TryPickupNearby(now);

        // 존이 바뀐 뒤 새 존이 다시 보내 주지 않은 것은 새 존에서 안 보이는 것이다.
        if (unconfirmed_.Count > 0 && now >= unconfirmedUntil_)
        {
            foreach (var stale in unconfirmed_.ToArray())
            {
                OnUnitDisappear(stale);
            }
        }

        // 서버가 격자에 넣는 좌표는 서버가 확인한 좌표다. 아직 없으면 내 좌표로.
        aoi_.Follow(float.IsNaN(serverX_) ? x_ : serverX_, float.IsNaN(serverY_) ? y_ : serverY_);
        combat_.Follow(mine_.Position);
        UpdateCamera(dt);
        // 시야 안 유닛 수: 내 존 플레이어·몬스터, 룻, 경계 너머(고스트)를 따로 센다(전에는 다 합쳐 "같은 존 플레이어"로 보였다).
        // 매 프레임이라 사전을 바로 돌아 할당 없이 센다(리뷰 C1-07).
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

        if (@event is not InputEventKey { Pressed: true, Echo: false } key || UiKit.Typing(GetViewport()))
        {
            return;
        }

        switch (key.PhysicalKeycode)
        {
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
            case Key.I:
                hud_.ToggleBag();
                break;
            case Key.M:
                hud_.ToggleMail();
                break;
            case Key.Escape:
                hud_.CloseWindows();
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
        var direction = Vector2.Zero;
        if (myHp_ <= 0)
        {
            return;   // 쓰러진 동안은 서버도 이동을 받지 않는다
        }

        if (tour_)
        {
            // 가까운 룻이 있으면 먼저 주우러 간다. 바로 위에 서면 멈춰서 줍기 결과를 기다린다.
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
            // --goto=x,y: 그 자리까지 걸어가 멈춘다. 도착한 뒤에는 손으로 움직일 수 있다.
            var toPoint = new Vector2(point.X - x_, point.Y - y_);
            if (toPoint.Length() <= myClass_.MoveSpeed * dt)
            {
                (x_, y_) = point;   // 마지막 한 걸음은 딱 맞춰 선다(넘어가 되돌아오며 떨지 않게)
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
        }

        if (direction == Vector2.Zero)
        {
            return;
        }

        direction = direction.Normalized() * myClass_.MoveSpeed * dt;
        // 월드 밖 좌표는 맡는 존이 없어서 서버가 이동을 처리할 곳을 못 찾는다. 처음부터 못 나가게 막는다.
        const float edge = 0.01f;
        x_ = Math.Clamp(x_ + direction.X, edge, ZoneLayout.WorldMaxX - edge);
        y_ = Math.Clamp(y_ + direction.Y, edge, ZoneLayout.WorldMaxY - edge);
        moveDirty_ = true;
        steppedAt_ = Now;
    }

    /// <summary>지금 카메라 모드(평소 / F3 시야 보기)의 거리 배율.</summary>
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

    private void UpdateCamera(float dt)
    {
        var focus = mine_?.Position ?? ToWorld(ZoneLayout.WorldMaxX / 2, ZoneLayout.WorldMaxY / 2);
        var wanted = focus + (new Vector3(0, 13f, 12f) * Zoom);
        // 표시 크기는 실제 카메라 거리(따라가는 중인 값)로 정해 줌을 바꿀 때 같이 자연스럽게 커지고 작아진다.
        var markerScale = Mathf.Clamp(camera_.Position.DistanceTo(focus) / 16f, 1f, 2.5f);
        mine_?.SetMarkerScale(markerScale);
        foreach (var other in others_.Values)
        {
            other.View.SetMarkerScale(markerScale);
        }

        camera_.Position = camera_.Position.Lerp(wanted, Mathf.Clamp(dt * 6f, 0f, 1f));
        camera_.LookAt(focus + new Vector3(0, 1f, 0), Vector3.Up);
    }

    private string BuildSummary() =>
        $"class={myClass_.Key} maxHp={myMaxHp_} level={myLevel_.Level} exp={myLevel_.Exp} expGained={expGained_} levelUps={levelUps_} zones={string.Join(">", zonesVisited_)} handoffs={handoffs_} othersSeen={othersSeen_.Count} " +
        $"chats={chatsReceived_} rttMs={rttMs_:F1} serverConfirmed={(!float.IsNaN(serverX_)).ToString().ToLowerInvariant()} " +
        $"monstersSeen={monstersSeen_.Count} ghostsSeen={ghostsSeen_.Count} attacks={attacksSent_} hits={hits_} hitsAcross={hitsAcross_} kills={kills_} deaths={deaths_} " +
        $"rejected={string.Join(",", rejected_.Select(pair => $"{RejectName(pair.Key)}:{pair.Value}"))} " +
        $"lootsSeen={lootsSeen_} pickups={pickupsSent_} pickedGold={pickedGold_} pickedItems={pickedItems_} grantedGold={grantedGold_} grantedItems={grantedItems_} " +
        $"reflectKills={reflectKills_} gold={gold_} " +
        $"bag={string.Join(",", bag_.Values.GroupBy(stack => stack.Type).Select(group => $"{group.Key}:{group.Sum(stack => stack.Count)}/{group.Count()}"))} " +
        $"pickupRejected={string.Join(",", pickupRejected_.Select(pair => $"{pair.Key}:{pair.Value}"))} " +
        $"skillNotifies={skillNotifies_} myCastsCanceled={myCastsCanceled_} othersAttacks={othersAttacks_} warned={warnedAttacks_} " +
        $"leadMs={(warnedAttacks_ > 0 ? leadSumMs_ / warnedAttacks_ : 0):F0}";

    /// <summary>서버 <c>Common::EAttackReject</c>(생성된 <see cref="AttackReject"/>). 요약 줄의 이름이라 바꾸지 않는다.</summary>
    private static string RejectName(byte reason) => reason switch
    {
        (byte)AttackReject.UnknownSkill => "skill",
        (byte)AttackReject.AttackerDead => "attackerDead",
        (byte)AttackReject.NoTarget => "noTarget",
        (byte)AttackReject.TargetDead => "targetDead",
        (byte)AttackReject.OutOfRange => "range",
        (byte)AttackReject.Cooldown => "cooldown",
        (byte)AttackReject.Casting => "casting",
        _ => $"#{reason}",
    };

    /// <summary>서버 좌표(x 오른쪽, y 위쪽)를 3D 좌표로. y가 클수록 화면 안쪽(-Z)이다.</summary>
    public static Vector3 ToWorld(float x, float y) => new(x * WorldScale, 0, -y * WorldScale);

    // ---- 바닥 ----

    private static void BuildGround(Node3D world, ModelLibrary models)
    {
        var width = ZoneLayout.WorldMaxX * WorldScale;
        var depth = ZoneLayout.WorldMaxY * WorldScale;
        var size = ZoneLayout.ZoneSize * WorldScale;

        // 월드 바깥의 어두운 땅. 끝이 허공으로 보이지 않게 넓게 깐다.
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
                MaterialOverride = new StandardMaterial3D
                {
                    AlbedoColor = ZoneColors[(zoneId - 1) % ZoneColors.Length],
                    Roughness = 1,
                },
                Position = center,
            });

            // 바닥에 눕힌 존 번호. 걸어 다니면서 지금 어느 존인지 눈으로 보인다.
            world.AddChild(FloorText($"ZONE {zoneId}", 140, center + new Vector3(0, 0.02f, 3.5f)));
            world.AddChild(FloorText(ZoneLayout.ProcessOf(zoneId), 56, center + new Vector3(0, 0.02f, 6f)));
        }

        // 존 경계선. 가로선(세로 이동 = 프로세스 경계)은 주황, 세로선(같은 프로세스)은 하늘색.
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
        for (var column = 1; column < ZoneLayout.ZonesPerRow; column++)
        {
            world.AddChild(Strip(new Vector3(column * size, 0.01f, -depth / 2), new Vector3(0.25f, 0.04f, depth), sameProcess));
        }

        for (var row = 1; row < ZoneLayout.ZoneRows; row++)
        {
            world.AddChild(Strip(new Vector3(width / 2, 0.01f, -row * size), new Vector3(width, 0.04f, 0.25f), crossProcess));
        }

        // 월드 끝 울타리. 서버가 맡는 좌표가 여기까지라는 표시다.
        var fence = new StandardMaterial3D { AlbedoColor = new Color("#5a4a3a"), Roughness = 0.9f };
        world.AddChild(Strip(new Vector3(width / 2, 0.3f, 0), new Vector3(width, 0.6f, 0.3f), fence));
        world.AddChild(Strip(new Vector3(width / 2, 0.3f, -depth), new Vector3(width, 0.6f, 0.3f), fence));
        world.AddChild(Strip(new Vector3(0, 0.3f, -depth / 2), new Vector3(0.3f, 0.6f, depth), fence));
        world.AddChild(Strip(new Vector3(width, 0.3f, -depth / 2), new Vector3(0.3f, 0.6f, depth), fence));

        AddTrees(world, models, width, depth, size);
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

    /// <summary>존 안에 두는 낮은 것(덤불 0.6m·어린 소나무 3m·바위). 시야와 유닛을 가리지 않게 낮은 것만 둔다.</summary>
    private static readonly string[] LowProps = ["bush", "bush", "rock_medium", "rock_field", "rock_small", "tree_pine_young"];

    /// <summary>월드 끝 울타리 바깥에 둘러 세우는 큰 나무(6.5~9m). 세계의 테두리일 뿐 안쪽 시야를 가리지 않는다.</summary>
    private static readonly string[] TallTrees = ["tree_pine", "tree_pine", "tree_oak", "tree_birch"];

    private const int LowPropsPerZone = 5;

    /// <summary>
    /// 나무와 바위(polyfork 모델, 실제 크기 그대로). 위치는 고정 시드라 창을 여러 개 띄워도 같은 자리에 선다.
    /// 존 안에는 낮은 것을 몇 개만, 큰 나무는 울타리 바깥에만 -- 위에서 비스듬히 보는 카메라라 큰 나무가 안에 있으면 유닛과 칸을 가린다.
    /// </summary>
    private static void AddTrees(Node3D world, ModelLibrary models, float width, float depth, float zoneSize)
    {
        var random = new Random(7);
        void Put(string model, Vector3 position)
        {
            var prop = models.CreateProp(model);
            prop.Position = position;
            prop.Rotation = new Vector3(0, (float)random.NextDouble() * Mathf.Tau, 0);
            world.AddChild(prop);
        }

        // 존 안: 존 가운데(입장 지점)와 경계선 근처는 비운다. 경계를 넘는 모습이 가려지지 않게 한다.
        // 비우는 폭은 50m 이상인 존에서 8m·3m 이고(지금 zones.csv 는 200), 작은 존(zones.csv 는 25 단위부터 허용)에서는 존 크기에 맞춰 줄인다 --
        // 고정 폭이면 작은 존에서 놓을 자리가 아예 없어 아래 반복이 끝나지 않는다. 시도 횟수에도 상한을 둔다.
        var centerClear = Mathf.Min(8f, zoneSize * 0.16f);
        var borderClear = Mathf.Min(3f, zoneSize * 0.06f);
        var columns = Mathf.RoundToInt(width / zoneSize);
        var rows = Mathf.RoundToInt(depth / zoneSize);
        for (var row = 0; row < rows; row++)
        {
            for (var column = 0; column < columns; column++)
            {
                for (int placed = 0, tries = 0; placed < LowPropsPerZone && tries < LowPropsPerZone * 50; tries++)
                {
                    var inZoneX = (float)random.NextDouble() * zoneSize;
                    var inZoneZ = (float)random.NextDouble() * zoneSize;
                    var nearCenter = Mathf.Abs(inZoneX - (zoneSize / 2)) < centerClear && Mathf.Abs(inZoneZ - (zoneSize / 2)) < centerClear;
                    var nearBorder = inZoneX < borderClear || inZoneX > zoneSize - borderClear
                        || inZoneZ < borderClear || inZoneZ > zoneSize - borderClear;
                    if (nearCenter || nearBorder)
                    {
                        continue;
                    }

                    Put(LowProps[random.Next(LowProps.Length)], new Vector3((column * zoneSize) + inZoneX, 0, -((row * zoneSize) + inZoneZ)));
                    placed++;
                }
            }
        }

        // 울타리 바깥: 네 변을 따라 8m 남짓 간격으로, 울타리에서 3~10m 떨어뜨려 띄엄띄엄.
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

    /// <summary>시야 안의 다른 유닛 하나(플레이어나 몬스터).</summary>
    private sealed class Remote(CharacterView view, UnitKind kind, string name)
    {
        public CharacterView View { get; } = view;
        public UnitKind Kind { get; } = kind;
        public float X { get; set; }
        public float Y { get; set; }
        public int Hp { get; private set; }
        public int MaxHp { get; private set; }

        /// <summary>지금 있는 존(<see cref="SetZone"/>). 내 존과 다르면 옆 존이 넘겨 준 고스트다.</summary>
        public uint Zone { get; private set; }

        private string zoneTag_ = string.Empty;
        private string levelTag_ = string.Empty;

        /// <summary>플레이어 이름 뒤의 " Lv N"(출현 통지·레벨 업 통지). 0 이면 붙이지 않는다(몬스터).</summary>
        public void SetLevel(byte level) => levelTag_ = LevelTag(level);

        public void SetHp(int hp, int maxHp)
        {
            (Hp, MaxHp) = (hp, maxHp);
            View.DisplayName = hp > 0 ? $"{zoneTag_}{name}{levelTag_}  HP {hp}/{maxHp}" : $"{zoneTag_}{name}{levelTag_}  (쓰러짐)";
            View.SetFade(hp > 0 ? 1f : 0.35f);
            View.SetHp(hp, maxHp);
        }

        /// <summary>내 존이 아닌 곳(경계 너머, 서버의 고스트)에 있으면 이름 앞에 그 존 번호를 붙인다.</summary>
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
