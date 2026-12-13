using System.Diagnostics;
using GameClient.Net;

namespace StressBot;

/// <summary>
/// 봇 하나 = 접속 하나. 멈춤 감지는 자기 이동 확인(TICK 레인이 확정)으로 한다 -- Echo 는 LB 스레드가 바로 돌려주므로
/// 레인이 교착해도 와서 기준이 못 된다.
/// </summary>
public sealed class Bot(int index, string name, Options options)
{
    private const double TickSeconds = 0.1;
    private const float LootDetourRange = 25f;
    private const float MonsterChaseRange = 30f;
    private const float ReflectNear = 10f;
    /// <summary>쫓지도 때리지도 않는다(ai = dummy). 전제: Program 이 봇을 띄우기 전에 채운다.</summary>
    public static IReadOnlySet<int> IgnoredMonsterTemplates { get; set; } = new HashSet<int>();

    /// <summary>전제: Program 이 봇을 띄우기 전에 채운다.</summary>
    public static IReadOnlyList<ClassSpec> Classes { get; set; } = [];

    // 첫 로그인에 실어 보낸다(서버는 새로 만들 때만 쓴다). 서버가 돌려준 직업이 다르면 이미 있던 계정이라 서버 값을 따른다.
    private readonly ClassSpec wanted_ = Classes[index % Classes.Count];
    private ClassSpec class_ = Classes[index % Classes.Count];
    private int hp_ = Classes[index % Classes.Count].MaxHp;
    private int mp_ = Classes[index % Classes.Count].MaxMp;   // 입장 뒤 Z2CMpNotify 로 서버 값을 받는다
    private readonly MpOrder mpOrder_ = new();

    /// <summary>서버가 로그인 결과로 알려 준 직업(입장 전엔 None).</summary>
    public CharacterClass Class { get; private set; }

    private const double PickupLostSeconds = 5.0;   // 결과가 이만큼 없으면 잃은 줍기로 버린다(안 버리면 뒤 짝이 계속 밀린다)

    private readonly Random random_ = new(index * 7919 + Environment.TickCount);
    private readonly Stopwatch clock_ = Stopwatch.StartNew();
    private readonly Dictionary<long, Unit> units_ = [];
    private readonly Dictionary<long, double> pickupSentAt_ = [];   // 다시 보내기 간격용
    private readonly Queue<double> pickupPending_ = [];             // 지연 짝용(결과 하나에 하나씩, 보낸 순서)
    private readonly double[] skillReadyAt_ = new double[ClassTable.MaxSkills];
    private readonly SkillWarnings warnings_ = new();
    private readonly CastLock cast_ = new();            // 시전 중엔 서서 기다린다(움직이면 서버가 취소한다)
    private readonly SelfSkillCooldown selfSkill_ = new();
    private readonly MoveCorrection moveCorrection_ = new();
    private double lastStepAt_ = -10;
    private const double StandStillBeforeCast = 0.15;   // 서버 틱 50ms x 3

    private GameLink? link_;
    private long myId_;
    private uint zoneId_;
    private float x_, y_;
    private float targetX_, targetY_;
    private double lastMoveSentAt_;
    private double lastSelfConfirmAt_;
    private readonly MoveAckTracker moveAcks_ = new((long)(MoveAckExpireSeconds * Stopwatch.Frequency), CountDroppedMove);
    public const double MoveAckExpireSeconds = 60;
    private double movingSince_ = -1;    // 서 있으면 -1
    private double nextChatAt_;
    // 시한(--handoff-every) 안에 응답이 없으면 버리고 응답 없음으로 센다: 남은 옛 시각이 다음 측정을 부풀리지 않게.
    private readonly PendingLatency handoff_ = new((long)(options.HandoffEvery * Stopwatch.Frequency));
    private PingTimer? ping_;   // --no-ping 이면 null
    private readonly LoginRetry loginRetry_ = new();
    private bool loginFailed_;

    public int Index => index;

    /// <summary>ping 만 보낸다(--idle): 무패킷 시간 초과에 걸리지 않는지 본다.</summary>
    public bool Idle => index < options.IdleBots;
    public bool Entered { get; private set; }

    /// <summary>측정 구간을 열어도 된다(BotReadiness). Program 의 다른 Task 가 읽는다.</summary>
    public bool Ready => BotReadiness.IsReady(options.Mode, options.HomeZone, entered: Entered, idle: Idle, arrived: Volatile.Read(ref arrived_));
    private bool WaitsForHomeZone => BotReadiness.WaitsForHomeZone(options.Mode, options.HomeZone);
    private bool arrived_;
    public long Gold { get; private set; } = -1;

    /// <summary>로그인 전엔 default(레벨 0).</summary>
    public Packets.LevelInfo Level { get; private set; }
    public Dictionary<ushort, int> Items { get; } = [];
    private readonly BagState bag_ = new();

    private double Now => clock_.Elapsed.TotalSeconds;

    /// <summary>움직이지 않았으면 0.</summary>
    public double SilentSeconds => Entered && movingSince_ >= 0 ? Now - Math.Max(lastSelfConfirmAt_, movingSince_) : 0;

    private sealed class Unit(UnitKind kind, byte variant, float x, float y, int hp)
    {
        public UnitKind Kind { get; } = kind;
        public byte Variant { get; } = variant;
        public float X { get; set; } = x;
        public float Y { get; set; } = y;
        public int Hp { get; set; } = hp;
    }

    /// <param name="stopActing">새 요청만 멈춘다. 받은 결과는 계속 처리한다.</param>
    /// <param name="stop">stopActing 뒤 잠시 뒤에 온다 -- 마지막 줍기 결과까지 받아야 DB 합과 맞는다.</param>
    public async Task RunAsync(CancellationToken stopActing, CancellationToken stop)
    {
        link_ = new GameLink();
        var colon = options.Server.LastIndexOf(':');
        var error = await link_.ConnectAsync(options.Server[..colon], int.Parse(options.Server[(colon + 1)..]), TimeSpan.FromSeconds(10));
        if (error is not null)
        {
            Stats.Count(Stats.CloseReasons, "connect: " + error);
            return;
        }

        Interlocked.Increment(ref Stats.Connected);
        Send(PacketId.C2WLogin, Packets.Login(name, options.Password, wanted_.Id));
        nextChatAt_ = Now + random_.NextDouble() * (options.Mode == "gather" ? GatherChatSeconds : 30);
        ping_ = options.Ping ? new PingTimer(Now) : null;

        using var timer = new PeriodicTimer(TimeSpan.FromSeconds(TickSeconds));
        try
        {
            while (await timer.WaitForNextTickAsync(stop))
            {
                if (link_.ClosedReason is { } reason)
                {
                    Interlocked.Increment(ref Stats.Disconnected);
                    Stats.Count(Stats.CloseReasons, reason);
                    return;
                }

                Drain();

                if (loginFailed_)
                {
                    return;   // 연결은 finally 가 닫는다
                }

                // 306(같은 계정의 앞선 접속이 나가는 중)이면 같은 연결로 다시 보낸다.
                if (loginRetry_.Due(Now))
                {
                    Send(PacketId.C2WLogin, Packets.Login(name, options.Password, wanted_.Id));
                    Interlocked.Increment(ref Stats.LoginRetries);
                }

                // 서버는 로그인 전에도 13초 무패킷이면 끊는다(keepalive.timeout_ms).
                if (ping_ is { } ping && ping.Due(Now, inZone: Entered))
                {
                    Send(PacketId.C2WPing, new Packets.C2WPing().ToBytes());
                    Interlocked.Increment(ref Stats.PingsSent);
                }

                if (Entered && !stopActing.IsCancellationRequested && !Idle)
                {
                    Act();
                }
                else
                {
                    movingSince_ = -1;
                }
            }
        }
        catch (OperationCanceledException)
        {
        }
        finally
        {
            moveAcks_.Clear();   // 남은 이동도 세지게
            link_.Dispose();
        }
    }

    private void Send(PacketId id, byte[] body)
    {
        link_!.Send(id, body);
        Interlocked.Increment(ref Stats.PacketsOut);
    }

    private void Drain()
    {
        while (link_!.TryDequeue(out var packet))
        {
            Interlocked.Increment(ref Stats.PacketsIn);
            Interlocked.Add(ref Stats.BytesIn, Packets.HeaderSize + packet.Body.Length);
            switch (packet.Id)
            {
                case PacketId.W2CLogin:
                    if (Packets.TryReadLoginResult(packet.Body, out var loginError, out _, out _, out var loginClass, out var loginLevel) && loginError == 0)
                    {
                        Interlocked.Increment(ref Stats.LoggedIn);
                        Class = loginClass;
                        Level = loginLevel;
                        class_ = Classes.FirstOrDefault(spec => spec.Id == loginClass) is { Name.Length: > 0 } known ? known : wanted_;
                        hp_ = class_.MaxHp;
                        mp_ = class_.MaxMp;
                        Stats.Count(Stats.Classes, loginClass.ToString());
                    }
                    else if (!loginRetry_.OnRefused(loginError, Now))
                    {
                        Stats.Count(Stats.CloseReasons, $"login error {loginError}");
                        loginFailed_ = true;
                    }

                    break;

                case PacketId.Z2CEnterZoneNotify:
                    if (Packets.TryReadEnterZone(packet.Body, out var playerId, out var zoneId))
                    {
                        // 들어갈 존과 같은 입장 통지만 이 넘기의 응답이다(앞 넘기의 늦은 통지는 PendingLatency 가 버린다).
                        if (Entered && zoneId != zoneId_ && handoff_.Complete(packet.ReceivedAt, zoneId) is { } handoffMs && Stats.Measuring)
                        {
                            Stats.HandoffLatency.Add(handoffMs);
                        }

                        OnEnterZone(playerId, zoneId);
                    }

                    break;

                case PacketId.Z2CMoveNotify:
                    if (Packets.TryReadMoves(packet.Body, out var moves))
                    {
                        foreach (var move in moves)
                        {
                            if (move.UnitId == myId_)
                            {
                                lastSelfConfirmAt_ = Now;
                                MatchMoveAck(move.Position.X, move.Position.Y, packet.ReceivedAt);
                            }
                            else if (units_.TryGetValue(move.UnitId, out var unit))
                            {
                                unit.X = move.Position.X;
                                unit.Y = move.Position.Y;
                            }
                        }
                    }

                    break;

                case PacketId.Z2CMoveCorrect:
                    if (moveCorrection_.OnCorrect(packet.Body, Send) is { } corrected)
                    {
                        // 보간 없이 그 자리로(그 좌표는 OnCorrect 가 이미 보냈다): 다음 걸음은 서버가 받아들인 좌표에서 잰다.
                        (x_, y_) = (corrected.X, corrected.Y);
                        lastMoveSentAt_ = Now;
                        moveAcks_.Clear();
                        Interlocked.Increment(ref Stats.MoveCorrected);
                        Stats.Count(Stats.MoveCorrectReasons, corrected.Reason.ToString());
                    }

                    break;

                case PacketId.Z2CUnitAppear:
                    if (Packets.TryReadUnitAppear(packet.Body, out var appeared))
                    {
                        foreach (var info in appeared.Where(info => info.UnitId != myId_))
                        {
                            if (info.Kind == UnitKind.Loot && !units_.ContainsKey(info.UnitId))
                            {
                                Interlocked.Increment(ref Stats.LootsSeen);
                            }

                            units_[info.UnitId] = new Unit(info.Kind, info.Variant, info.Position.X, info.Position.Y, info.Hp);
                        }
                    }

                    break;

                case PacketId.Z2CUnitDisappear:
                    if (Packets.TryReadUnitDisappear(packet.Body, out var gone))
                    {
                        foreach (var unitId in gone)
                        {
                            units_.Remove(unitId);
                            pickupSentAt_.Remove(unitId);
                        }
                    }

                    break;

                case PacketId.Z2CChatNotify:
                    if (Packets.TryReadChat(packet.Body, out var chatSender, out var chatText) && chatSender != myId_
                        && LatencyStamp.TryRead(chatText, out var chatSentAt))
                    {
                        Interlocked.Increment(ref Stats.StampedChatsIn);
                        if (Stats.InMeasureWindow(chatSentAt))   // 준비 중 몫을 섞지 않는다
                        {
                            Stats.ChatLatency.Add(LatencyStamp.ElapsedMs(chatSentAt, packet.ReceivedAt));
                        }
                    }

                    break;

                case PacketId.Z2CSkillNotify:
                    Interlocked.Increment(ref Stats.SkillNotifies);
                    if (Packets.Z2CSkillNotify.TryRead(packet.Body, out var notify))
                    {
                        OnSkillNotify(notify);
                    }

                    break;

                case PacketId.Z2CAttackNotify:
                    Interlocked.Increment(ref Stats.AttackNotifies);
                    if (Packets.Z2CAttackNotify.TryRead(packet.Body, out var attack))
                    {
                        var (attacker, target, targetHp) = (attack.Attacker, attack.Target, attack.TargetHp);
                        if (attacker != myId_)
                        {
                            CountWarned(attacker, target, attack.Skill);
                        }

                        if (attacker == myId_)
                        {
                            Interlocked.Increment(ref Stats.Hits);
                            if (targetHp == 0)
                            {
                                Interlocked.Increment(ref Stats.Kills);
                                if (class_.Skills.Any(skill => skill.IsSelf && skill.Id == attack.Skill))
                                {
                                    Interlocked.Increment(ref Stats.ReflectKills);
                                }
                            }
                        }

                        if (target == myId_)
                        {
                            // 옛 존 피격은 새 존 입장 HP 보다 늦게 닿을 수 있다(Z2CHpNotify 와 같은 거르기). 거른 통지는 쓰러짐 집계에도 쓰지 않는다.
                            if (OwnHpFilter.Accept(attack.ZoneId, zoneId_))
                            {
                                if (attack.KnockTo != attack.TargetAt)
                                {
                                    // 서버가 나를 밀었다: 그 좌표를 되보낼 때까지 서버는 내 이동을 버린다(EMoveReject.Knocked).
                                    (x_, y_) = (attack.KnockTo.X, attack.KnockTo.Y);
                                    Send(PacketId.C2ZMove, Packets.Move(x_, y_));
                                    lastMoveSentAt_ = Now;
                                    moveAcks_.Clear();
                                    Interlocked.Increment(ref Stats.KnockedSelf);
                                }

                                hp_ = targetHp;
                                if (targetHp == 0)
                                {
                                    Interlocked.Increment(ref Stats.Deaths);
                                }
                            }
                        }
                        else if (units_.TryGetValue(target, out var hurt))
                        {
                            hurt.Hp = targetHp;
                        }
                    }

                    break;

                case PacketId.Z2CAttackRejected:
                    // 미리 막아 둔 시전 기술이 거절되면 CastStart 가 오지 않는다 -- 서서 기다리지 않게 푼다.
                    if (Packets.TryReadAttackRejected(packet.Body, out _, out var refusedSkill, out var refusedReason))
                    {
                        // Cooldown 거절은 서버 문제가 아니라 지연 차이다(보낸 시각 기준 쿨다운) -- 따로 센다.
                        Interlocked.Increment(ref refusedReason == SelfSkillCooldown.RejectCooldown ? ref Stats.AttackCooldownRejected : ref Stats.AttackRejected);
                        cast_.OnRejected(refusedSkill);
                        if (selfSkill_.OnRejected(refusedSkill, refusedReason, Now) is { } restore)
                        {
                            skillReadyAt_[restore.Slot] = restore.ReadyAt;
                        }
                        else if (AttackCooldown.OnRejected(class_.Skills, skillReadyAt_, refusedSkill, refusedReason, Now) is { } retry)
                        {
                            skillReadyAt_[retry.Slot] = retry.ReadyAt;
                        }
                    }

                    break;

                case PacketId.Z2CMpNotify:
                    if (Packets.Z2CMpNotify.TryRead(packet.Body, out var mpNotify) && mpOrder_.Accept(mpNotify.ZoneId, mpNotify.Seq))
                    {
                        mp_ = mpNotify.Mp;
                    }

                    break;

                case PacketId.Z2CHpNotify:
                    if (Packets.Z2CHpNotify.TryRead(packet.Body, out var hpNotify))
                    {
                        if (hpNotify.UnitId == myId_)
                        {
                            if (OwnHpFilter.Accept(hpNotify.ZoneId, zoneId_))
                            {
                                hp_ = hpNotify.Hp;
                            }
                        }
                        else if (units_.TryGetValue(hpNotify.UnitId, out var healed))
                        {
                            healed.Hp = hpNotify.Hp;
                        }
                    }

                    break;

                case PacketId.Z2CLevelUpNotify:
                    if (Packets.TryReadLevelUp(packet.Body, out var leveled, out _, out var levelHp, out _) && leveled == myId_)
                    {
                        hp_ = levelHp;
                        Interlocked.Increment(ref Stats.LevelUps);
                    }

                    break;

                case PacketId.Z2CRespawnNotify:
                    if (Packets.TryReadRespawn(packet.Body, out var revived, out var rx, out var ry, out var rhp))
                    {
                        if (revived == myId_)
                        {
                            // 쓰러지기 직전 보낸 이동은 서버가 지웠을 수 있다: 서버는 다음 걸음을 이 좌표에서 잰다.
                            (x_, y_, hp_) = (rx, ry, rhp);
                        }
                        else if (units_.TryGetValue(revived, out var unit))
                        {
                            (unit.X, unit.Y, unit.Hp) = (rx, ry, rhp);
                        }
                    }

                    break;

                case PacketId.Z2CTaskResult:
                    if (Packets.TryReadTaskResult(packet.Body, out var errorCode, out var requestPacketId, out var tasks))
                    {
                        OnTaskResult(errorCode, requestPacketId, tasks);
                    }

                    break;
            }
        }
    }

    private void OnEnterZone(long playerId, uint zoneId)
    {
        mpOrder_.Reset(zoneId);
        if (!Entered)
        {
            Entered = true;
            Interlocked.Increment(ref Stats.Entered);
            (x_, y_) = ZoneLayout.CenterOf(zoneId);
            PickWanderTarget();
        }
        else if (zoneId != zoneId_)
        {
            Interlocked.Increment(ref Stats.Handoffs);
        }

        if (!arrived_ && BotReadiness.EnterMarksArrival(options.Mode, options.HomeZone, enteredZone: zoneId))
        {
            Volatile.Write(ref arrived_, true);
        }

        myId_ = playerId;
        zoneId_ = zoneId;
        units_.Clear();
        pickupSentAt_.Clear();
        moveAcks_.Clear();
        // pickupPending_ 은 비우지 않는다: 떠난 존에 보낸 줍기도 결과가 온다(거절로). 비우면 그 결과가 새 존의 줍기와 짝지어진다.
        lastSelfConfirmAt_ = Now;
        Send(PacketId.C2ZMove, Packets.Move(x_, y_));
    }

    private void OnTaskResult(int errorCode, ushort requestPacketId, Packets.TaskRecord[] tasks)
    {
        // 요청 번호 0 = 서버가 먼저 한 작업(처치 즉시 지급 등). DB 에 들어간 값이라 줍기처럼 덮되(check-db 대조) 줍기 지연 짝에는 넣지 않는다.
        if (requestPacketId == 0)
        {
            if (errorCode == 0)
            {
                ApplyGains(tasks, granted: true);
            }

            return;
        }

        if (requestPacketId != (ushort)PacketId.C2ZPickup)
        {
            return;
        }

        // 순서대로 짝짓는다: 같은 봇의 줍기는 한 레인에서 순서대로 처리되고 요청마다 결과가 하나 온다.
        // pickupSentAt_ 으로 짝짓지 않는다 -- 룻이 사라지면 지워지고 다시 보내면 덮인다.
        while (pickupPending_.TryPeek(out var stale) && Now - stale > PickupLostSeconds)
        {
            pickupPending_.Dequeue();
            Interlocked.Increment(ref Stats.PickupsLost);
        }

        if (pickupPending_.TryDequeue(out var sentAt) && Stats.Measuring)
        {
            Stats.AddPickupLatency(TimeSpan.FromSeconds(Now - sentAt));
        }

        if (errorCode != 0)
        {
            Stats.Count(Stats.PickupRejected, errorCode);
            return;
        }

        ApplyGains(tasks, granted: false);
    }

    private void TrackMove() => moveAcks_.Track(x_, y_, Stopwatch.GetTimestamp());

    private void MatchMoveAck(float x, float y, long receivedAt)
    {
        if (!moveAcks_.TryMatch(x, y, out var sentAt) || !Stats.SentInMeasureWindow(sentAt))
        {
            return;
        }

        if (Stats.Measuring)
        {
            Stats.MoveAckLatency.Add(LatencyStamp.ElapsedMs(sentAt, receivedAt));
        }
        else
        {
            Interlocked.Increment(ref Stats.MoveAcksUnacked);
        }
    }

    private static void CountDroppedMove(long sentAt, MoveAckDrop reason)
    {
        if (!Stats.SentInMeasureWindow(sentAt))
        {
            return;
        }

        if (!Stats.Measuring)
        {
            Interlocked.Increment(ref Stats.MoveAcksUnacked);
            return;
        }

        switch (reason)
        {
            case MoveAckDrop.Merged:
                Interlocked.Increment(ref Stats.MoveAcksMerged);
                break;
            case MoveAckDrop.Cleared:
                Interlocked.Increment(ref Stats.MoveAcksCleared);
                break;
            default:
                Interlocked.Increment(ref Stats.MoveAcksExpired);
                break;
        }
    }

    private void ApplyGains(Packets.TaskRecord[] tasks, bool granted)
    {
        foreach (var task in tasks)
        {
            if (bag_.TryApply(task, out var stack, out var removed))
            {
                Items[stack.TemplateId] = bag_.CountOf(stack.TemplateId);
                if (!removed)
                {
                    Interlocked.Increment(ref granted ? ref Stats.GrantedItems : ref Stats.PickedItems);
                }

                continue;
            }

            switch (task.Kind)
            {
                case TaskKinds.CurrencyUpdate when TaskKinds.TryReadCurrencyUpdate(task, out var currency, out _)
                                                   && currency.Type == CurrencyType.Gold:
                    Gold = currency.Amount;
                    Interlocked.Increment(ref granted ? ref Stats.GrantedGold : ref Stats.PickedGold);
                    break;
                case TaskKinds.LevelUpdate when TaskKinds.TryReadLevelUpdate(task, out var level, out _):
                    Level = level;   // 절대값(DB 에 쓴 값) -- 더하지 않고 덮는다
                    Interlocked.Increment(ref Stats.ExpGrants);
                    break;
            }
        }
    }

    private void Act()
    {
        var now = Now;
        if (hp_ <= 0)
        {
            movingSince_ = -1;   // 쓰러진 동안은 서버가 이동을 받지 않는다(STALL 로 세지 않게)
            return;
        }

        switch (options.Mode)
        {
            case "gather":
                ActGather(now);
                return;
            case "handoff":
                ActHandoff(now);
                return;
        }

        if (cast_.IsCasting(now))
        {
            movingSince_ = -1;   // STALL 로 세지 않게(시전 중엔 서 있다)
            TryPickup(now);
            return;
        }

        var (goalX, goalY, stopAt) = ChooseGoal();
        if (Chase.Step(x_, y_, goalX, goalY, stopAt, class_.MoveSpeed * (float)TickSeconds) is { } next)
        {
            x_ = Math.Clamp(next.X, 0.01f, ZoneLayout.WorldMaxX - 0.01f);
            y_ = Math.Clamp(next.Y, 0.01f, ZoneLayout.WorldMaxY - 0.01f);
            Send(PacketId.C2ZMove, Packets.Move(x_, y_));
            TrackMove();
            Interlocked.Increment(ref Stats.MovesSent);
            lastMoveSentAt_ = now;
            lastStepAt_ = now;
            if (movingSince_ < 0)
            {
                movingSince_ = now;
            }
        }
        else
        {
            movingSince_ = -1;
            if (now - lastMoveSentAt_ > 1.0)
            {
                // 서 있어도 가끔 좌표를 다시 알린다(클라이언트의 하트비트와 같다).
                Send(PacketId.C2ZMove, Packets.Move(x_, y_));
                lastMoveSentAt_ = now;
            }
        }

        TryAttack(now);
        TryPickup(now);

        if (options.Chat && now >= nextChatAt_)
        {
            nextChatAt_ = now + 20 + random_.NextDouble() * 20;
            Send(PacketId.C2ZChat, Packets.Chat($"{name} 부하 테스트 중"));
            Interlocked.Increment(ref Stats.Chats);
        }
    }

    private const double GatherChatSeconds = 2.0;
    private const double GatherMoveSeconds = 1.0;
    private const float GatherRadius = 5f;
    private const float HandoffMargin = 3f;

    /// <summary>handoff 에서 모두가 같은 때에 방향을 바꾸도록 실행 전체가 같이 본다.</summary>
    public static readonly Stopwatch RunClock = Stopwatch.StartNew();

    // 도착했으면 false.
    private bool WalkToward(float goalX, float goalY, double now)
    {
        if (Chase.Step(x_, y_, goalX, goalY, 0f, class_.MoveSpeed * (float)TickSeconds) is not { } next)
        {
            return false;
        }

        x_ = Math.Clamp(next.X, 0.01f, ZoneLayout.WorldMaxX - 0.01f);
        y_ = Math.Clamp(next.Y, 0.01f, ZoneLayout.WorldMaxY - 0.01f);
        SendMove(now);
        return true;
    }

    private void SendMove(double now)
    {
        Send(PacketId.C2ZMove, Packets.Move(x_, y_));
        TrackMove();
        Interlocked.Increment(ref Stats.MovesSent);
        lastMoveSentAt_ = now;
        lastStepAt_ = now;
        if (movingSince_ < 0)
        {
            movingSince_ = now;
        }
    }

    // 채팅은 존 전체라 모두가 받는다 -- 받는 봇이 지연을 잰다.
    private void ActGather(double now)
    {
        var (gx, gy) = options.GatherAt;
        var far = MathF.Sqrt(((x_ - gx) * (x_ - gx)) + ((y_ - gy) * (y_ - gy))) > GatherRadius;
        if (!far && !arrived_)
        {
            Volatile.Write(ref arrived_, true);
        }

        if (far)
        {
            WalkToward(gx, gy, now);
        }
        else if (now - lastMoveSentAt_ >= GatherMoveSeconds)
        {
            var angle = random_.NextDouble() * Math.PI * 2;
            var radius = random_.NextDouble() * GatherRadius;
            x_ = gx + (float)(Math.Cos(angle) * radius);
            y_ = gy + (float)(Math.Sin(angle) * radius);
            SendMove(now);
        }
        else
        {
            movingSince_ = -1;
        }

        if (now >= nextChatAt_)
        {
            nextChatAt_ = now + GatherChatSeconds;
            Send(PacketId.C2ZChat, Packets.Chat(LatencyStamp.Make(Stopwatch.GetTimestamp())));
            Interlocked.Increment(ref Stats.Chats);
        }
    }

    /// <summary>CenterY = 첫 존 세로 가운데.</summary>
    public static (uint West, uint East, float BoundaryX, float CenterY) HandoffBoundary()
    {
        var west = ZoneLayout.Ids[0];
        var (cx, cy) = ZoneLayout.CenterOf(west);
        var boundaryX = ZoneLayout.MinXOf(west) + ZoneLayout.ZoneSize;
        return (west, ZoneLayout.ZoneIdOf(boundaryX + 1, cy), boundaryX, cy);
    }

    private void ActHandoff(double now)
    {
        var lostBefore = handoff_.Lost;
        handoff_.Expire(Stopwatch.GetTimestamp());
        var (_, _, boundaryX, centerY) = HandoffBoundary();
        var eastSide = (long)(RunClock.Elapsed.TotalSeconds / options.HandoffEvery) % 2 == 1;
        var goalX = boundaryX + (eastSide ? HandoffMargin : -HandoffMargin);
        var goalY = centerY + ((index * 37) % 81) - 40;
        var before = ZoneLayout.ZoneIdOf(x_, y_);
        if (!WalkToward(goalX, goalY, now))
        {
            if (!arrived_)
            {
                Volatile.Write(ref arrived_, true);
            }

            movingSince_ = -1;
            if (now - lastMoveSentAt_ > 1.0)
            {
                SendMove(now);
                movingSince_ = -1;
            }
        }
        else if (ZoneLayout.ZoneIdOf(x_, y_) != before && ZoneLayout.ZoneIdOf(x_, y_) != zoneId_)
        {
            // 표 = 들어갈 존(입장 통지의 존과 짝짓는다).
            handoff_.Start(Stopwatch.GetTimestamp(), ZoneLayout.ZoneIdOf(x_, y_));
        }

        if (handoff_.Lost != lostBefore && Stats.Measuring)
        {
            Interlocked.Add(ref Stats.HandoffsLost, handoff_.Lost - lostBefore);
        }
    }

    private (float X, float Y, float StopAt) ChooseGoal()
    {
        // 가는 길의 몬스터를 쫓으면 그 자리에 바로 다시 서는 몬스터(학살 숲)에 묶여 --home-zone 에 닿지 못한다.
        if (WaitsForHomeZone && !arrived_)
        {
            if (MathF.Abs(targetX_ - x_) + MathF.Abs(targetY_ - y_) < 2f)
            {
                PickWanderTarget();
            }

            return (targetX_, targetY_, 0f);
        }

        if (Nearest(UnitKind.Loot, LootDetourRange) is { } loot)
        {
            return (loot.X, loot.Y, 0.5f);
        }

        if (Nearest(UnitKind.Monster, MonsterChaseRange) is { } monster)
        {
            return (monster.X, monster.Y, Chase.StopDistance(class_.BasicAttack.Range));
        }

        if (MathF.Abs(targetX_ - x_) + MathF.Abs(targetY_ - y_) < 2f)
        {
            PickWanderTarget();
        }

        return (targetX_, targetY_, 0f);
    }

    private void PickWanderTarget()
    {
        // 대부분은 지금 존(--home-zone 이면 그 존) 안에서, 가끔은 월드 아무 곳(존 이동·핸드오프가 일어난다).
        // --home-zone 은 그 존에 처음 들어갈 때까지 곧장 간다: 도중에 월드 아무 곳을 고르면 준비(전원 도착)가 늦어진다.
        var headingHome = WaitsForHomeZone && !arrived_;
        if (!headingHome && random_.NextDouble() < options.CrossZoneChance)
        {
            targetX_ = (float)(random_.NextDouble() * ZoneLayout.WorldMaxX);
            targetY_ = (float)(random_.NextDouble() * ZoneLayout.WorldMaxY);
        }
        else
        {
            var zone = options.HomeZone != 0 ? options.HomeZone : ZoneLayout.IsValid(zoneId_) ? zoneId_ : ZoneLayout.ZoneIdOf(x_, y_);
            targetX_ = ZoneLayout.MinXOf(zone) + 5 + (float)(random_.NextDouble() * (ZoneLayout.ZoneSize - 10));
            targetY_ = ZoneLayout.MinYOf(zone) + 5 + (float)(random_.NextDouble() * (ZoneLayout.ZoneSize - 10));
        }
    }

    private (long Id, float X, float Y, float Distance)? Nearest(UnitKind kind, float within, bool includeOtherZones = false)
    {
        (long, float, float, float)? best = null;
        var bestDistance = within;
        foreach (var (unitId, unit) in units_)
        {
            if (unit.Kind != kind || (kind == UnitKind.Monster && (unit.Hp <= 0 || IgnoredMonsterTemplates.Contains((int)unit.Variant))))
            {
                continue;
            }

            // 경계 너머 몬스터는 쫓지 않는다(따라가면 존을 넘는다). 때리기는 한다(서버가 고스트로 판정해 경계 타격으로 넘긴다).
            if (kind == UnitKind.Monster && !includeOtherZones && ZoneLayout.ZoneIdOf(unit.X, unit.Y) != zoneId_)
            {
                continue;
            }

            var distance = MathF.Sqrt(((unit.X - x_) * (unit.X - x_)) + ((unit.Y - y_) * (unit.Y - y_)));
            if (distance < bestDistance)
            {
                bestDistance = distance;
                best = (unitId, unit.X, unit.Y, distance);
            }
        }

        return best;
    }

    private void TryAttack(double now)
    {
        // 뒤 칸부터 = 큰 기술 먼저.
        var last = options.Skills == "basic" ? 0 : class_.Skills.Count - 1;
        for (var index = last; index >= 0; index--)
        {
            var skill = class_.Skills[index];
            // MP 가 모자란 기술은 건너뛴다(서버가 NotEnoughMp 로 거절한다). 기본 공격은 0 이라 늘 남는다.
            if (skill.MpCost > mp_)
            {
                continue;
            }

            // 반사 처치는 대상이 없어 몬스터가 ReflectNear 안에 있을 때만 켠다.
            if (skill.IsSelf)
            {
                if (SelfSkillCooldown.CanSend(cast_.IsCasting(now), now, skillReadyAt_[index]) && Nearest(UnitKind.Monster, ReflectNear) is not null)
                {
                    skillReadyAt_[index] = selfSkill_.OnSent(skill.Id, index, skillReadyAt_[index], now, skill.Cooldown);
                    Send(PacketId.C2ZAttack, Packets.Attack(0, skill.Id));
                    Interlocked.Increment(ref Stats.Attacks);
                    return;   // ReflectsUsed 는 여기가 아니라 EffectStart 에서 센다
                }

                continue;
            }

            // 시전 기술은 서 있을 때만 -- 막 멈춘 직후엔 마지막 이동 요청이 다음 서버 틱에 들어가 시전이 취소된다.
            var walking = movingSince_ >= 0 || now - lastStepAt_ < StandStillBeforeCast;
            if (now < skillReadyAt_[index] || (skill.CastMs > 0 && walking) ||
                Nearest(UnitKind.Monster, skill.Range, includeOtherZones: true) is not { } target)
            {
                continue;
            }

            skillReadyAt_[index] = AttackCooldown.OnSent(now, skill.Cooldown);
            cast_.OnSent(skill, now);
            Send(PacketId.C2ZAttack, Packets.Attack(skill.NeedsTarget ? target.Id : 0, skill.Id));
            Interlocked.Increment(ref Stats.Attacks);
            return;
        }
    }

    private void OnSkillNotify(Packets.Z2CSkillNotify notify)
    {
        if (notify.Caster == myId_)
        {
            if (notify.Phase == SkillPhase.CastStart)
            {
                cast_.OnCastStart(notify.DurationMs, Now);
            }
            else if (notify.Phase == SkillPhase.CastCancel)
            {
                cast_.OnCastCancel();
                Interlocked.Increment(ref Stats.CastsCanceled);
            }
            else if (notify.Phase == SkillPhase.EffectStart && selfSkill_.OnEffectStart(notify.Skill, Now) is { } confirmed)
            {
                skillReadyAt_[confirmed.Slot] = confirmed.ReadyAt;   // 쿨다운은 받은 시각부터(서버보다 먼저 끝나지 않게)
                Interlocked.Increment(ref Stats.ReflectsUsed);
            }

            return;
        }

        warnings_.OnNotify(notify.Caster, notify.Skill, notify.Target, notify.Phase, notify.DurationMs, Now);
    }

    // 예고를 먼저 받았으면 그만큼 미리 본 것이다(화면 동기 측정).
    private void CountWarned(long attacker, long target, byte skill)
    {
        Interlocked.Increment(ref Stats.OthersAttacks);
        if (warnings_.OnResult(attacker, skill, target, Now) is { } lead)
        {
            Interlocked.Increment(ref Stats.WarnedAttacks);
            Interlocked.Add(ref Stats.LeadSumMs, (long)(lead * 1000));
        }
    }

    private void TryPickup(double now)
    {
        const float reach = Pickup.Range - 0.5f;
        foreach (var (unitId, unit) in units_)
        {
            if (unit.Kind != UnitKind.Loot)
            {
                continue;
            }

            var dx = unit.X - x_;
            var dy = unit.Y - y_;
            if ((dx * dx) + (dy * dy) > reach * reach || now - pickupSentAt_.GetValueOrDefault(unitId, -10) < 0.5)
            {
                continue;
            }

            pickupSentAt_[unitId] = now;
            pickupPending_.Enqueue(now);
            Send(PacketId.C2ZPickup, Packets.Pickup(unitId));
            Interlocked.Increment(ref Stats.PickupsSent);
        }
    }
}
