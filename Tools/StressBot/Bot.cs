using System.Diagnostics;
using GameClient.Net;

namespace StressBot;

/// <summary>
/// 봇 하나 = 접속 하나. 로그인 → 입장 뒤 0.1초마다
///   1. 받은 패킷을 처리하고(시야, 전투, 줍기 결과)
///   2. 가까운 룻이 있으면 주우러, 없으면 가까운 몬스터에게, 없으면 아무 곳으로 걸어가고
///   3. 사거리 안 몬스터를 때리고, 줍는 거리 안 룻에 줍기를 보낸다.
///
/// **멈춤 감지**: 움직이는 동안은 서버가 내 이동을 둘레(나 포함)에 돌려준다(TICK 레인이 확정). 그 확인이 오래 안 오면
/// "이 봇의 존이 멈췄다"로 본다 -- Echo 는 LB 스레드가 바로 돌려주므로 레인이 교착해도 오기 때문에 기준으로 쓰지 않는다.
/// </summary>
public sealed class Bot(int index, string name, Options options)
{
    private const double TickSeconds = 0.1;
    private const float LootDetourRange = 25f;
    private const float MonsterChaseRange = 30f;
    private const float ReflectNear = 10f;   // 반사 처치(자기 효과)는 몬스터가 이 거리 안에 있을 때만 켠다
    /// <summary>쫓지도 때리지도 않는 몬스터 종류(monsters.csv 의 ai = dummy). Program 이 봇을 띄우기 전에 채운다.</summary>
    public static IReadOnlySet<int> IgnoredMonsterTemplates { get; set; } = new HashSet<int>();

    /// <summary>직업 표(classes.csv, id 순서). Program 이 봇을 띄우기 전에 채운다. 봇은 번호대로 번갈아 고른다(기사·마법사 반반).</summary>
    public static IReadOnlyList<ClassSpec> Classes { get; set; } = [];

    /// <summary>
    /// 이 봇의 직업. 계정은 실행마다 새 이름이라 첫 로그인에 직업을 실어 보내 한 번에 만든다(서버는 새로 만들 때만 이 값을 쓴다).
    /// 서버가 돌려준 직업(<see cref="Class"/>)이 이것과 다르면 이미 있던 계정이다 -- 수치는 서버 쪽 값을 따른다.
    /// </summary>
    private readonly ClassSpec wanted_ = Classes[index % Classes.Count];
    private ClassSpec class_ = Classes[index % Classes.Count];
    private int hp_ = Classes[index % Classes.Count].MaxHp;   // 직업 최대 HP(서버 통지로 갱신)

    /// <summary>서버가 로그인 결과로 알려 준 직업(입장 전엔 None).</summary>
    public CharacterClass Class { get; private set; }

    private const double PickupLostSeconds = 5.0;   // 이만큼 지나도 결과가 없는 줍기는 잃은 것으로 본다(지연 짝 맞추기용)

    private readonly Random random_ = new(index * 7919 + Environment.TickCount);
    private readonly Stopwatch clock_ = Stopwatch.StartNew();
    private readonly Dictionary<long, Unit> units_ = [];
    private readonly Dictionary<long, double> pickupSentAt_ = [];   // 룻마다 마지막으로 보낸 시각(다시 보내기 간격용)
    private readonly Queue<double> pickupPending_ = [];             // 보낸 줍기의 시각, 보낸 순서대로(결과 하나에 하나씩 짝)
    private readonly double[] skillReadyAt_ = new double[ClassTable.MaxSkills];   // 기술 칸마다 다시 쓸 수 있는 시각
    private readonly SkillWarnings warnings_ = new();   // 남의 시전·투사체 예고를 공격 한 번씩 결과와 짝짓는다(화면 동기 측정)
    private readonly CastLock cast_ = new();            // 내 시전이 끝나는 시각. 그동안 서서 기다린다(움직이면 서버가 취소한다)
    private readonly SelfSkillCooldown selfSkill_ = new();   // 반사 처치의 예상 쿨다운(서버가 거절하면 되돌린다)
    private double lastStepAt_ = -10;   // 마지막으로 위치를 옮긴 시각
    private const double StandStillBeforeCast = 0.15;   // 시전 기술 전에 서 있어야 하는 시간(서버 틱 50ms x 3)

    private GameLink? link_;
    private long myId_;
    private uint zoneId_;
    private float x_, y_;
    private float targetX_, targetY_;
    private double lastMoveSentAt_;
    private double lastSelfConfirmAt_;   // 서버가 내 이동을 돌려준 마지막 시각
    private double movingSince_ = -1;    // 확인을 기다리기 시작한 시각(서 있으면 -1)
    private double nextChatAt_;
    // handoff: 경계를 넘는 이동을 보낸 시각. 입장 통지가 --handoff-every 초 안에 안 오거나 다음 경계 넘기가 먼저 오면 버리고
    // 응답 없음(Stats.HandoffsLost)으로 센다 -- 남은 옛 시각이 다음 측정을 부풀리지 않게(12-07 리뷰 C1-10).
    private readonly PendingLatency handoff_ = new((long)(options.HandoffEvery * Stopwatch.Frequency));
    private PingTimer? ping_;   // 살아 있다는 알림(로비 3초·존 안 5초). --no-ping 이면 null
    private readonly LoginRetry loginRetry_ = new();   // 306(같은 계정의 앞선 접속이 남음)이면 잠시 뒤 같은 연결로 다시 로그인
    private bool loginFailed_;   // 로그인이 끝내 실패했다(다른 오류, 또는 306 다시 보내기 상한) -- 연결을 닫고 끝낸다

    public int Index => index;

    /// <summary>로그인만 하고 아무것도 하지 않는 봇(--idle 의 앞 번호들). ping 만 보낸다 -- 무패킷 시간 초과에 걸리지 않는지 본다.</summary>
    public bool Idle => index < options.IdleBots;
    public bool Entered { get; private set; }

    /// <summary>
    /// 준비가 끝났다(측정 구간을 열어도 된다, 12-07 4차 리뷰 C1-02). wander·idle 봇은 입장, gather 는 입장 + 모이는 원 안에 한 번 도착,
    /// handoff 는 입장 + 경계 옆 첫 목표에 한 번 도착. Program 이 전원이 준비되면 측정 시작 표시를 찍는다(다른 스레드가 읽는다).
    /// </summary>
    public bool Ready => Entered && (Idle || options.Mode is not ("gather" or "handoff") || Volatile.Read(ref arrived_));
    private bool arrived_;
    public long Gold { get; private set; } = -1;

    /// <summary>레벨·경험치(로그인 결과의 DB 값, 그 뒤 처치 경험치 태스크로 덮는다). 로그인 전엔 default(레벨 0).</summary>
    public Packets.LevelInfo Level { get; private set; }
    public Dictionary<ItemType, int> Items { get; } = [];
    private readonly Dictionary<long, (ItemType Type, int Count)> stacks_ = [];

    private double Now => clock_.Elapsed.TotalSeconds;

    /// <summary>이동 확인이 끊긴 지 몇 초인가(움직이지 않았으면 0).</summary>
    public double SilentSeconds => Entered && movingSince_ >= 0 ? Now - Math.Max(lastSelfConfirmAt_, movingSince_) : 0;

    private sealed class Unit(UnitKind kind, ItemType variant, float x, float y, int hp)
    {
        public UnitKind Kind { get; } = kind;
        public ItemType Variant { get; } = variant;
        public float X { get; set; } = x;
        public float Y { get; set; } = y;
        public int Hp { get; set; } = hp;
    }

    /// <param name="stopActing">끝낼 때가 되면 새 요청을 멈춘다. 그 뒤에도 받은 결과는 계속 처리한다.</param>
    /// <param name="stop">연결을 닫는다. stopActing 뒤 잠시 기다렸다가 온다 -- 마지막 줍기 결과까지 받아야 DB 합과 맞는다.</param>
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
                    return;   // 연결은 finally 가 닫는다. 이유는 CloseReasons 에 "login error N" 으로 셌다
                }

                // 같은 계정의 앞선 접속(같은 --prefix 의 앞 실행, 죽은 봇의 반쯤 열린 연결)이 나가는 중이면 서버가 306 으로 답한다 -- 같은 연결로 다시 보낸다.
                if (loginRetry_.Due(Now))
                {
                    Send(PacketId.C2WLogin, Packets.Login(name, options.Password, wanted_.Id));
                    Interlocked.Increment(ref Stats.LoginRetries);
                }

                // 서버는 접속 뒤(로그인 전 포함) 13초 동안 아무 패킷도 없으면 끊는다(world.cfg keepalive.timeout_ms). 조용한 봇(--idle)도 이것으로 버틴다.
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
            link_.Dispose();
        }
    }

    private void Send(PacketId id, byte[] body)
    {
        link_!.Send(id, body);
        Interlocked.Increment(ref Stats.PacketsOut);
    }

    // ---- 받기 ----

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
                        Stats.Count(Stats.Classes, loginClass.ToString());
                    }
                    else if (!loginRetry_.OnRefused(loginError, Now))
                    {
                        // 다시 보내지 않는 오류이거나 306 다시 보내기 상한을 넘었다. 예전에는 연결을 둔 채 ping 만 보내며 끝까지 남았다(5차 리뷰 C1-01).
                        Stats.Count(Stats.CloseReasons, $"login error {loginError}");
                        loginFailed_ = true;
                    }

                    break;

                case PacketId.Z2CEnterZoneNotify:
                    if (Packets.TryReadEnterZone(packet.Body, out var playerId, out var zoneId))
                    {
                        // 들어갈 존과 같은 입장 통지만 이 넘기의 응답이다(앞 넘기의 늦은 통지는 PendingLatency 가 버린다, 12-07 4차 리뷰 C1-03).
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
                            }
                            else if (units_.TryGetValue(move.UnitId, out var unit))
                            {
                                unit.X = move.Position.X;
                                unit.Y = move.Position.Y;
                            }
                        }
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

                            units_[info.UnitId] = new Unit(info.Kind, (ItemType)info.Variant, info.Position.X, info.Position.Y, info.Hp);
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
                    // gather: 남이 보낸 시각을 실은 채팅이면 받는 쪽 지연(보낸 봇 → 서버 → 나). 내 채팅은 빼고 받는 쪽만 센다.
                    if (Packets.TryReadChat(packet.Body, out var chatSender, out var chatText) && chatSender != myId_
                        && LatencyStamp.TryRead(chatText, out var chatSentAt))
                    {
                        Interlocked.Increment(ref Stats.StampedChatsIn);
                        if (Stats.InMeasureWindow(chatSentAt))   // 측정 시작 뒤에 보낸 채팅만(준비 중 몫을 섞지 않는다)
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
                            hp_ = targetHp;
                            if (targetHp == 0)
                            {
                                Interlocked.Increment(ref Stats.Deaths);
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
                        // Cooldown 거절은 서버 문제가 아니라 클라이언트 지연 차이다(보낸 시각 기준 쿨다운) -- 따로 센다(3차 리뷰 C1-01).
                        Interlocked.Increment(ref refusedReason == SelfSkillCooldown.RejectCooldown ? ref Stats.AttackCooldownRejected : ref Stats.AttackRejected);
                        cast_.OnRejected(refusedSkill);
                        if (selfSkill_.OnRejected(refusedSkill, refusedReason, Now) is { } restore)
                        {
                            skillReadyAt_[restore.Slot] = restore.ReadyAt;   // 서버가 쓰지 않은 쿨다운을 되돌리거나(Cooldown 이면 잠시 뒤 다시)
                        }
                        else if (AttackCooldown.OnRejected(class_.Skills, skillReadyAt_, refusedSkill, refusedReason, Now) is { } retry)
                        {
                            skillReadyAt_[retry.Slot] = retry.ReadyAt;   // 일반 기술의 Cooldown 거절은 잠시 뒤 다시(3차 리뷰 C1-01)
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
                            hp_ = rhp;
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

        myId_ = playerId;
        zoneId_ = zoneId;
        units_.Clear();
        pickupSentAt_.Clear();
        // pickupPending_ 은 비우지 않는다 -- 떠난 존에 보낸 줍기도 결과가 하나씩 온다(존 이동 중이면 거절로). 비우면 늦게 온
        // 그 결과가 새 존에서 보낸 줍기와 짝지어진다.
        lastSelfConfirmAt_ = Now;
        Send(PacketId.C2ZMove, Packets.Move(x_, y_));
    }

    private void OnTaskResult(int errorCode, ushort requestPacketId, Packets.TaskRecord[] tasks)
    {
        // 요청 번호 0 = 서버가 먼저 한 작업. 골드·아이템이면 처치 즉시 지급(내가 쓰러뜨린 몬스터의 룻, Docs/farming.html) --
        // DB 에 들어간 것이라 줍기와 똑같이 잔액·묶음을 덮는다(check-db 대조). 줍기 지연 짝에는 넣지 않는다.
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

        // 보낸 순서대로 하나씩 짝짓는다. 같은 봇의 줍기는 한 레인에서 순서대로 처리되고 요청마다 결과가 하나 온다.
        // 다시 보내기 시각(pickupSentAt_)과 따로 든다 -- 그건 룻이 사라지면 지워지고 다시 보내면 덮여 짝이 틀어진다.
        // 결과가 오지 않은 요청(연결·링크 문제)이 하나라도 남으면 이후 짝이 계속 밀린다. 너무 오래된 것은 잃은 것으로 버린다.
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

    // 줍기·처치 즉시 지급 결과의 골드(새 잔액)와 묶음(이제 이 개수), 처치 경험치의 레벨·경험치를 덮는다. granted 면 즉시 지급 쪽 카운터를 올린다.
    private void ApplyGains(Packets.TaskRecord[] tasks, bool granted)
    {
        foreach (var task in tasks)
        {
            switch (task.Kind)
            {
                case TaskKinds.CurrencyUpdate when TaskKinds.TryReadCurrencyUpdate(task, out var currency, out _)
                                                   && currency.Type == CurrencyType.Gold:
                    Gold = currency.Amount;
                    Interlocked.Increment(ref granted ? ref Stats.GrantedGold : ref Stats.PickedGold);
                    break;
                case TaskKinds.ItemAdd when TaskKinds.TryReadItemAdd(task, out var stack, out _):
                    OnStack(stack.ItemId, stack.ItemType, stack.Count, granted);
                    break;
                case TaskKinds.ItemCount when TaskKinds.TryReadItemCount(task, out var stack, out _):
                    OnStack(stack.ItemId, stack.ItemType, stack.Count, granted);
                    break;
                case TaskKinds.LevelUpdate when TaskKinds.TryReadLevelUpdate(task, out var level, out _):
                    Level = level;   // 절대값(DB 에 쓴 값 그대로) -- check-db 의 레벨·경험치 합과 맞춘다
                    Interlocked.Increment(ref Stats.ExpGrants);
                    break;
            }
        }
    }

    // 새 묶음이든 개수 변경이든 "이 묶음은 이제 이 개수"다.
    private void OnStack(long itemId, ItemType type, int count, bool granted)
    {
        stacks_[itemId] = (type, count);
        Items[type] = stacks_.Values.Where(stack => stack.Type == type).Sum(stack => stack.Count);
        Interlocked.Increment(ref granted ? ref Stats.GrantedItems : ref Stats.PickedItems);
    }

    // ---- 행동 ----

    private void Act()
    {
        var now = Now;
        if (hp_ <= 0)
        {
            movingSince_ = -1;   // 쓰러진 동안은 서버가 이동을 받지 않는다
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
            movingSince_ = -1;   // 시전 중엔 서서 기다린다(움직이면 서버가 취소한다)
            TryPickup(now);
            return;
        }

        var (goalX, goalY, stopAt) = ChooseGoal();
        if (Chase.Step(x_, y_, goalX, goalY, stopAt, class_.MoveSpeed * (float)TickSeconds) is { } next)
        {
            x_ = Math.Clamp(next.X, 0.01f, ZoneLayout.WorldMaxX - 0.01f);
            y_ = Math.Clamp(next.Y, 0.01f, ZoneLayout.WorldMaxY - 0.01f);
            Send(PacketId.C2ZMove, Packets.Move(x_, y_));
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

    // ---- 측정 모드 ----

    private const double GatherChatSeconds = 2.0;   // gather: 채팅 주기
    private const double GatherMoveSeconds = 1.0;   // gather: 모인 뒤 이동 주기
    private const float GatherRadius = 5f;          // gather: 모이는 원 반지름
    private const float HandoffMargin = 3f;         // handoff: 경계에서 이만큼 떨어진 두 점을 오간다

    /// <summary>handoff 모드가 모두 같은 때에 방향을 바꾸도록 실행 전체가 같이 보는 시계.</summary>
    public static readonly Stopwatch RunClock = Stopwatch.StartNew();

    // 걸어서 한 걸음(이동 속도 x 틱). 도착했으면 false.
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
        Interlocked.Increment(ref Stats.MovesSent);
        lastMoveSentAt_ = now;
        lastStepAt_ = now;
        if (movingSince_ < 0)
        {
            movingSince_ = now;
        }
    }

    /// <summary>
    /// --mode=gather: 전원이 한 점(--gather=x,y, 기본 첫 존 가운데) 반지름 5 안으로 걸어가 모인 뒤 1초마다 그 원 안의 새 자리로 옮기고,
    /// 2초마다 보낸 시각을 실은 채팅을 보낸다(채팅은 존 전체라 모두가 받는다 -- 받는 봇이 지연을 잰다). 공격·줍기는 하지 않는다.
    /// </summary>
    private void ActGather(double now)
    {
        var (gx, gy) = options.GatherAt;
        var far = MathF.Sqrt(((x_ - gx) * (x_ - gx)) + ((y_ - gy) * (y_ - gy))) > GatherRadius;
        if (!far && !arrived_)
        {
            Volatile.Write(ref arrived_, true);   // 모이는 원 안에 처음 들어왔다(준비 끝)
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

    /// <summary>첫 존과 그 오른쪽 존의 경계 x, 그 경계 위 y(첫 존 세로 가운데).</summary>
    public static (uint West, uint East, float BoundaryX, float CenterY) HandoffBoundary()
    {
        var west = ZoneLayout.Ids[0];
        var (cx, cy) = ZoneLayout.CenterOf(west);
        var boundaryX = ZoneLayout.MinXOf(west) + ZoneLayout.ZoneSize;
        return (west, ZoneLayout.ZoneIdOf(boundaryX + 1, cy), boundaryX, cy);
    }

    /// <summary>
    /// --mode=handoff: 전원이 첫 존과 오른쪽 존의 경계 양쪽 두 점(경계 ± 3, 세로는 봇마다 ±40 안)을 --handoff-every 초(기본 5)마다 같은 때에
    /// 오간다. 경계를 넘는 이동을 보낸 때부터 새 존의 입장 통지까지를 잰다(Stats.HandoffLatency). 공격·줍기·채팅은 하지 않는다.
    /// </summary>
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
                Volatile.Write(ref arrived_, true);   // 경계 옆 첫 목표에 처음 닿았다(준비 끝)
            }

            movingSince_ = -1;
            if (now - lastMoveSentAt_ > 1.0)
            {
                SendMove(now);   // 서 있어도 가끔 좌표를 다시 알린다(돌아다니기와 같다)
                movingSince_ = -1;
            }
        }
        else if (ZoneLayout.ZoneIdOf(x_, y_) != before && ZoneLayout.ZoneIdOf(x_, y_) != zoneId_)
        {
            // 앞 경계 넘기가 아직 응답이 없으면 그것은 응답 없음으로 센다. 표 = 들어갈 존(입장 통지의 존과 짝짓는다).
            handoff_.Start(Stopwatch.GetTimestamp(), ZoneLayout.ZoneIdOf(x_, y_));
        }

        if (handoff_.Lost != lostBefore && Stats.Measuring)
        {
            Interlocked.Add(ref Stats.HandoffsLost, handoff_.Lost - lostBefore);
        }
    }

    /// <summary>룻 &gt; 몬스터 &gt; 돌아다니기 순으로 갈 곳을 정한다. stopAt 은 그만큼 가까워지면 멈추는 거리.</summary>
    private (float X, float Y, float StopAt) ChooseGoal()
    {
        if (Nearest(UnitKind.Loot, LootDetourRange) is { } loot)
        {
            return (loot.X, loot.Y, 0.5f);
        }

        if (Nearest(UnitKind.Monster, MonsterChaseRange) is { } monster)
        {
            // 기사는 붙고(근거리 5 - 1.5), 마법사는 사거리 끝에서 멈춘다.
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
        // 대부분은 지금 존 안에서, 가끔은 월드 아무 곳(존 이동·핸드오프가 일어난다).
        if (random_.NextDouble() < options.CrossZoneChance)
        {
            targetX_ = (float)(random_.NextDouble() * ZoneLayout.WorldMaxX);
            targetY_ = (float)(random_.NextDouble() * ZoneLayout.WorldMaxY);
        }
        else
        {
            var zone = ZoneLayout.IsValid(zoneId_) ? zoneId_ : ZoneLayout.ZoneIdOf(x_, y_);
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

            // 경계 너머(다른 존) 몬스터는 쫓아가지 않는다(따라가면 존을 넘는다). 때리기는 한다 -- 서버가 고스트로 판정해 그 존에
            // 넘긴다(경계 타격). 사거리는 여유 없이 같은 값으로 거른다.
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
        // --skills=all: 직업 기술 중 쓸 수 있는 것을 뒤 칸부터(큰 기술 먼저). --skills=basic: 기본 공격(첫 칸)만.
        var last = options.Skills == "basic" ? 0 : class_.Skills.Count - 1;
        for (var index = last; index >= 0; index--)
        {
            var skill = class_.Skills[index];
            // 자기 효과(반사 처치)는 대상이 없다 -- 쓸 수 있고 몬스터가 가까이 있으면 켠다(쿨다운 30초라 가끔).
            if (skill.IsSelf)
            {
                if (SelfSkillCooldown.CanSend(cast_.IsCasting(now), now, skillReadyAt_[index]) && Nearest(UnitKind.Monster, ReflectNear) is not null)
                {
                    skillReadyAt_[index] = selfSkill_.OnSent(skill.Id, index, skillReadyAt_[index], now, skill.Cooldown);
                    Send(PacketId.C2ZAttack, Packets.Attack(0, skill.Id));
                    Interlocked.Increment(ref Stats.Attacks);
                    return;   // 켠 수(ReflectsUsed)는 보낸 수가 아니라 서버가 켰다고 알린 수(EffectStart)로 센다(리뷰 R4)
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

    // 시전 시작·취소, 투사체 출발. 내 것이면 시전 시각을 서버 값으로 맞추고, 남의 것이면 예고로 적어 둔다(화면 동기 측정).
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
                skillReadyAt_[confirmed.Slot] = confirmed.ReadyAt;   // 쿨다운은 받은 시각부터(서버보다 먼저 끝나지 않게, 2차 리뷰 C1-03)
                Interlocked.Increment(ref Stats.ReflectsUsed);   // 서버가 켰다고 알린 것만 센다(거절된 요청은 빠진다)
            }

            return;
        }

        warnings_.OnNotify(notify.Caster, notify.Skill, notify.Target, notify.Phase, notify.DurationMs, Now);
    }

    // 남의 공격 결과 하나. 그 공격의 예고를 먼저 받았으면 그만큼 미리 본 것이다(예고 하나는 공격 한 번에만 -- SkillWarnings).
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
