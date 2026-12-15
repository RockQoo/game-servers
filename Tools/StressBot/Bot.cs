using System.Diagnostics;
using GameClient.Net;

namespace StressBot;

/// <summary>
/// 봇 하나 = 접속 하나. 멈춤 감지는 자기 이동 확인(TICK 레인이 확정)으로 한다 -- Echo 는 LB 스레드가 바로 돌려주므로
/// 레인이 교착해도 와서 기준이 못 된다.
/// </summary>
public sealed class Bot(Int32 index, string name, Options options)
{
    private const double TickSeconds = 0.1;
    private const float LootDetourRange = 25f;
    private const float MonsterChaseRange = 30f;
    private const float ReflectNear = 10f;
    public const Int32 ConnectTimeoutSeconds = 10;
    private const Int32 RandomSeedPrime = 7919;
    // wander 첫 채팅은 0 ~ 이 초 안, 그다음은 ChatIntervalMinSeconds + 0 ~ ChatIntervalJitterSeconds 초마다
    private const Int32 FirstChatWindowSeconds = 30;
    private const Int32 ChatIntervalMinSeconds = 20;
    private const Int32 ChatIntervalJitterSeconds = 20;
    private const float WorldEdgeInset = 0.01f;
    // handoff 세로 자리: 경계 가운데에서 봇마다 (번호 x Step) % Count - Half (-40 ~ +40)
    private const Int32 HandoffSpreadStep = 37;
    private const Int32 HandoffSpreadCount = 81;
    private const Int32 HandoffSpreadHalf = 40;
    private const float LootStopDistance = 0.5f;
    private const Int32 WanderZoneMargin = 5;
    private const Int32 MsPerSecond = 1000;
    // 줍기를 보낸 적 없는 룻의 보낸 시각(다시 보내기 간격 검사를 바로 통과)
    private const Int32 PickupNeverSentAt = -10;
    private const double PickupResendSeconds = 0.5;
    /// <summary>쫓지도 때리지도 않는다(ai = dummy). 전제: Program 이 봇을 띄우기 전에 채운다.</summary>
    public static IReadOnlySet<Int32> IgnoredMonsterTemplates { get; set; } = new HashSet<Int32>();

    /// <summary>전제: Program 이 봇을 띄우기 전에 채운다.</summary>
    public static IReadOnlyList<ClassSpec> Classes { get; set; } = [];

    // 첫 로그인에 실어 보낸다(서버는 새로 만들 때만 쓴다). 서버가 돌려준 직업이 다르면 이미 있던 계정이라 서버 값을 따른다.
    private readonly ClassSpec _wanted = Classes[index % Classes.Count];
    private ClassSpec _class = Classes[index % Classes.Count];
    private Int32 _hp = Classes[index % Classes.Count].MaxHp;
    // 입장 뒤 Z2CMpNotify 로 서버 값을 받는다
    private Int32 _mp = Classes[index % Classes.Count].MaxMp;
    private readonly MpOrder _mpOrder = new();

    /// <summary>서버가 로그인 결과로 알려 준 직업(입장 전엔 None).</summary>
    public CharacterClass Class { get; private set; }

    // 결과가 이만큼 없으면 잃은 줍기로 버린다(안 버리면 뒤 짝이 계속 밀린다)
    private const double PickupLostSeconds = 5.0;

    private readonly Random _random = new(index * RandomSeedPrime + Environment.TickCount);
    private readonly Stopwatch _clock = Stopwatch.StartNew();
    private readonly Dictionary<Int64, Unit> _units = [];
    // 다시 보내기 간격용
    private readonly Dictionary<Int64, double> _pickupSentTimes = [];
    // 지연 짝용(결과 하나에 하나씩, 보낸 순서)
    private readonly Queue<double> _pendingPickupTimes = [];
    private readonly double[] _skillReadyTimes = new double[ClassTable.MaxSkills];
    private readonly SkillWarnings _warnings = new();
    // 시전 중엔 서서 기다린다(움직이면 서버가 취소한다)
    private readonly CastLock _cast = new();
    private readonly SelfSkillCooldown _selfSkill = new();
    private readonly MoveCorrection _moveCorrection = new();
    private double _lastStepAt = -10;
    // 서버 틱 50ms x 3
    private const double StandStillBeforeCast = 0.15;

    private GameLink? _link;
    private Int64 _myId;
    private UInt32 _zoneId;
    private float _x, _y;
    private float _targetX, _targetY;
    private double _lastMoveSentAt;
    private double _lastSelfConfirmAt;
    private readonly MoveAckTracker _moveAcks =
        new((Int64)(MoveAckExpireSeconds * Stopwatch.Frequency), CountDroppedMove);
    public const double MoveAckExpireSeconds = 60;
    // 서 있으면 -1
    private double _movingSince = -1;
    private double _nextChatAt;
    // 시한(--handoff-every) 안에 응답이 없으면 버리고 응답 없음으로 센다: 남은 옛 시각이 다음 측정을 부풀리지 않게.
    private readonly PendingLatency _handoff = new((Int64)(options.HandoffEvery * Stopwatch.Frequency));
    // --no-ping 이면 null
    private PingTimer? _ping;
    private readonly LoginRetry _loginRetry = new();
    private bool _hasLoginFailed;

    public Int32 Index => index;

    /// <summary>ping 만 보낸다(--idle): 무패킷 시간 초과에 걸리지 않는지 본다.</summary>
    public bool IsIdle => index < options.IdleBots;
    public bool HasEntered { get; private set; }

    /// <summary>측정 구간을 열어도 된다(BotReadiness). Program 의 다른 Task 가 읽는다.</summary>
    public bool IsReady => BotReadiness.IsReady(options.Mode, options.HomeZone, hasEntered: HasEntered, isIdle: IsIdle,
        hasArrived: Volatile.Read(ref _hasArrived));
    private bool ShouldWaitForHomeZone => BotReadiness.ShouldWaitForHomeZone(options.Mode, options.HomeZone);
    private bool _hasArrived;
    public Int64 Gold { get; private set; } = -1;

    /// <summary>로그인 전엔 default(레벨 0).</summary>
    public Packets.LevelInfo Level { get; private set; }
    public Dictionary<UInt16, Int32> Items { get; } = [];
    private readonly BagState _bag = new();

    private double Now => _clock.Elapsed.TotalSeconds;

    /// <summary>움직이지 않았으면 0.</summary>
    public double SilentSeconds =>
        HasEntered && _movingSince >= 0 ? Now - Math.Max(_lastSelfConfirmAt, _movingSince) : 0;

    private sealed class Unit(UnitKind kind, Byte variant, float x, float y, Int32 hp)
    {
        public UnitKind Kind { get; } = kind;
        public Byte Variant { get; } = variant;
        public float X { get; set; } = x;
        public float Y { get; set; } = y;
        public Int32 Hp { get; set; } = hp;
    }

    /// <param name="stopActing">새 요청만 멈춘다. 받은 결과는 계속 처리한다.</param>
    /// <param name="stop">stopActing 뒤 잠시 뒤에 온다 -- 마지막 줍기 결과까지 받아야 DB 합과 맞는다.</param>
    public async Task RunAsync(CancellationToken stopActing, CancellationToken stop)
    {
        _link = new GameLink();
        var colon = options.Server.LastIndexOf(':');
        var error = await _link.ConnectAsync(options.Server[..colon], Int32.Parse(options.Server[(colon + 1)..]),
            TimeSpan.FromSeconds(ConnectTimeoutSeconds));
        if (error is not null)
        {
            Stats.Count(Stats.CloseReasons, "connect: " + error);
            return;
        }

        Interlocked.Increment(ref Stats.Connected);
        Send(PacketId.C2WLogin, Packets.Login(name, options.Password, _wanted.Id));
        _nextChatAt = Now + _random.NextDouble()
            * (options.Mode == "gather" ? GatherChatSeconds : FirstChatWindowSeconds);
        _ping = options.IsPingEnabled ? new PingTimer(Now) : null;

        using var timer = new PeriodicTimer(TimeSpan.FromSeconds(TickSeconds));
        try
        {
            while (await timer.WaitForNextTickAsync(stop))
            {
                if (_link.ClosedReason is { } reason)
                {
                    Interlocked.Increment(ref Stats.Disconnected);
                    Stats.Count(Stats.CloseReasons, reason);
                    return;
                }

                Drain();

                if (_hasLoginFailed)
                {
                    // 연결은 finally 가 닫는다
                    return;
                }

                // 306(같은 계정의 앞선 접속이 나가는 중)이면 같은 연결로 다시 보낸다.
                if (_loginRetry.Due(Now))
                {
                    Send(PacketId.C2WLogin, Packets.Login(name, options.Password, _wanted.Id));
                    Interlocked.Increment(ref Stats.LoginRetries);
                }

                // 서버는 로그인 전에도 13초 무패킷이면 끊는다(keepalive.timeout_ms).
                if (_ping is { } ping && ping.Due(Now, isInZone: HasEntered))
                {
                    Send(PacketId.C2WPing, new Packets.C2WPing().ToBytes());
                    Interlocked.Increment(ref Stats.PingsSent);
                }

                if (HasEntered && !stopActing.IsCancellationRequested && !IsIdle)
                {
                    Act();
                }
                else
                {
                    _movingSince = -1;
                }
            }
        }
        catch (OperationCanceledException)
        {
        }
        finally
        {
            // 남은 이동도 세지게
            _moveAcks.Clear();
            _link.Dispose();
        }
    }

    private void Send(PacketId id, Byte[] bodyBytes)
    {
        _link!.Send(id, bodyBytes);
        Interlocked.Increment(ref Stats.PacketsOut);
    }

    private void Drain()
    {
        while (_link!.TryDequeue(out var packet))
        {
            Interlocked.Increment(ref Stats.PacketsIn);
            Interlocked.Add(ref Stats.BytesIn, Packets.HeaderSize + packet.BodyBytes.Length);
            switch (packet.Id)
            {
                case PacketId.W2CLogin:
                    if (Packets.TryReadLoginResult(packet.BodyBytes, out var loginError, out _, out _,
                        out var loginClass,
                        out var loginLevel) && loginError == 0)
                    {
                        Interlocked.Increment(ref Stats.LoggedIn);
                        Class = loginClass;
                        Level = loginLevel;
                        _class = Classes.FirstOrDefault(spec => spec.Id == loginClass) is { Name.Length: > 0 } known
                            ? known : _wanted;
                        _hp = _class.MaxHp;
                        _mp = _class.MaxMp;
                        Stats.Count(Stats.Classes, loginClass.ToString());
                    }
                    else if (!_loginRetry.OnRefused(loginError, Now))
                    {
                        Stats.Count(Stats.CloseReasons, $"login error {loginError}");
                        _hasLoginFailed = true;
                    }

                    break;

                case PacketId.Z2CEnterZoneNotify:
                    if (Packets.TryReadEnterZone(packet.BodyBytes, out var playerId, out var zoneId))
                    {
                        // 들어갈 존과 같은 입장 통지만 이 넘기의 응답이다(앞 넘기의 늦은 통지는 PendingLatency 가 버린다).
                        if (HasEntered && zoneId != _zoneId
                            && _handoff.Complete(packet.ReceivedAt, zoneId) is { } handoffMs && Stats.IsMeasuring)
                        {
                            Stats.HandoffLatency.Add(handoffMs);
                        }

                        OnEnterZone(playerId, zoneId);
                    }

                    break;

                case PacketId.Z2CMoveNotify:
                    if (Packets.TryReadMoves(packet.BodyBytes, out var moves))
                    {
                        foreach (var move in moves)
                        {
                            if (move.UnitId == _myId)
                            {
                                _lastSelfConfirmAt = Now;
                                MatchMoveAck(move.Position.X, move.Position.Y, packet.ReceivedAt);
                            }
                            else if (_units.TryGetValue(move.UnitId, out var unit))
                            {
                                unit.X = move.Position.X;
                                unit.Y = move.Position.Y;
                            }
                        }
                    }

                    break;

                case PacketId.Z2CMoveCorrect:
                    if (_moveCorrection.OnCorrect(packet.BodyBytes, Send) is { } corrected)
                    {
                        // 보간 없이 그 자리로(그 좌표는 OnCorrect 가 이미 보냈다): 다음 걸음은 서버가 받아들인 좌표에서 잰다.
                        (_x, _y) = (corrected.X, corrected.Y);
                        _lastMoveSentAt = Now;
                        _moveAcks.Clear();
                        Interlocked.Increment(ref Stats.MoveCorrected);
                        Stats.Count(Stats.MoveCorrectReasons, corrected.Reason.ToString());
                    }

                    break;

                case PacketId.Z2CUnitAppear:
                    if (Packets.TryReadUnitAppear(packet.BodyBytes, out var appearedUnits))
                    {
                        foreach (var info in appearedUnits.Where(info => info.UnitId != _myId))
                        {
                            if (info.Kind == UnitKind.Loot && !_units.ContainsKey(info.UnitId))
                            {
                                Interlocked.Increment(ref Stats.LootsSeen);
                            }

                            _units[info.UnitId] =
                                new Unit(info.Kind, info.Variant, info.Position.X, info.Position.Y, info.Hp);
                        }
                    }

                    break;

                case PacketId.Z2CUnitDisappear:
                    if (Packets.TryReadUnitDisappear(packet.BodyBytes, out var goneUnitIds))
                    {
                        foreach (var unitId in goneUnitIds)
                        {
                            _units.Remove(unitId);
                            _pickupSentTimes.Remove(unitId);
                        }
                    }

                    break;

                case PacketId.Z2CChatNotify:
                    if (Packets.TryReadChat(packet.BodyBytes, out var chatSender, out var chatText)
                        && chatSender != _myId
                        && LatencyStamp.TryRead(chatText, out var chatSentAt))
                    {
                        Interlocked.Increment(ref Stats.StampedChatsIn);
                        // 준비 중 몫을 섞지 않는다
                        if (Stats.IsInMeasureWindow(chatSentAt))
                        {
                            Stats.ChatLatency.Add(LatencyStamp.ElapsedMs(chatSentAt, packet.ReceivedAt));
                        }
                    }

                    break;

                case PacketId.Z2CSkillNotify:
                    Interlocked.Increment(ref Stats.SkillNotifies);
                    if (Packets.Z2CSkillNotify.TryRead(packet.BodyBytes, out var notify))
                    {
                        OnSkillNotify(notify);
                    }

                    break;

                case PacketId.Z2CAttackNotify:
                    Interlocked.Increment(ref Stats.AttackNotifies);
                    if (Packets.Z2CAttackNotify.TryRead(packet.BodyBytes, out var attack))
                    {
                        var (attacker, target, targetHp) = (attack.Attacker, attack.Target, attack.TargetHp);
                        if (attacker != _myId)
                        {
                            CountWarned(attacker, target, attack.Skill);
                        }

                        if (attacker == _myId)
                        {
                            Interlocked.Increment(ref Stats.Hits);
                            if (targetHp == 0)
                            {
                                Interlocked.Increment(ref Stats.Kills);
                                if (_class.Skills.Any(skill => skill.IsSelf && skill.Id == attack.Skill))
                                {
                                    Interlocked.Increment(ref Stats.ReflectKills);
                                }
                            }
                        }

                        if (target == _myId)
                        {
                            // 옛 존 피격은 새 존 입장 HP 보다 늦게 닿을 수 있다(Z2CHpNotify 와 같은 거르기). 거른 통지는 쓰러짐 집계에도 쓰지 않는다.
                            if (OwnHpFilter.ShouldAccept(attack.ZoneId, _zoneId))
                            {
                                if (attack.KnockTo != attack.TargetAt)
                                {
                                    // 서버가 나를 밀었다: 그 좌표를 되보낼 때까지 서버는 내 이동을 버린다(EMoveReject.Knocked).
                                    (_x, _y) = (attack.KnockTo.X, attack.KnockTo.Y);
                                    Send(PacketId.C2ZMove, Packets.Move(_x, _y));
                                    _lastMoveSentAt = Now;
                                    _moveAcks.Clear();
                                    Interlocked.Increment(ref Stats.KnockedSelf);
                                }

                                _hp = targetHp;
                                if (targetHp == 0)
                                {
                                    Interlocked.Increment(ref Stats.Deaths);
                                }
                            }
                        }
                        else if (_units.TryGetValue(target, out var hurt))
                        {
                            hurt.Hp = targetHp;
                        }
                    }

                    break;

                case PacketId.Z2CAttackRejected:
                    // 미리 막아 둔 시전 기술이 거절되면 CastStart 가 오지 않는다 -- 서서 기다리지 않게 푼다.
                    if (Packets.TryReadAttackRejected(packet.BodyBytes, out _, out var refusedSkill,
                        out var refusedReason))
                    {
                        // Cooldown 거절은 서버 문제가 아니라 지연 차이다(보낸 시각 기준 쿨다운) -- 따로 센다.
                        Interlocked.Increment(ref refusedReason == SelfSkillCooldown.RejectCooldown
                                ? ref Stats.AttackCooldownRejected : ref Stats.AttackRejected);
                        _cast.OnRejected(refusedSkill);
                        if (_selfSkill.OnRejected(refusedSkill, refusedReason, Now) is { } restore)
                        {
                            _skillReadyTimes[restore.Slot] = restore.ReadyAt;
                        }
                        else if (AttackCooldown.OnRejected(_class.Skills, _skillReadyTimes, refusedSkill, refusedReason,
                            Now) is { } retry)
                        {
                            _skillReadyTimes[retry.Slot] = retry.ReadyAt;
                        }
                    }

                    break;

                case PacketId.Z2CMpNotify:
                    if (Packets.Z2CMpNotify.TryRead(packet.BodyBytes, out var mpNotify)
                        && _mpOrder.Accept(mpNotify.ZoneId, mpNotify.Seq))
                    {
                        _mp = mpNotify.Mp;
                    }

                    break;

                case PacketId.Z2CHpNotify:
                    if (Packets.Z2CHpNotify.TryRead(packet.BodyBytes, out var hpNotify))
                    {
                        if (hpNotify.UnitId == _myId)
                        {
                            if (OwnHpFilter.ShouldAccept(hpNotify.ZoneId, _zoneId))
                            {
                                _hp = hpNotify.Hp;
                            }
                        }
                        else if (_units.TryGetValue(hpNotify.UnitId, out var healed))
                        {
                            healed.Hp = hpNotify.Hp;
                        }
                    }

                    break;

                case PacketId.Z2CLevelUpNotify:
                    if (Packets.TryReadLevelUp(packet.BodyBytes, out var leveled, out _, out var levelHp, out _)
                        && leveled == _myId)
                    {
                        _hp = levelHp;
                        Interlocked.Increment(ref Stats.LevelUps);
                    }

                    break;

                case PacketId.Z2CRespawnNotify:
                    if (Packets.TryReadRespawn(packet.BodyBytes, out var revived, out var rx, out var ry, out var rhp))
                    {
                        if (revived == _myId)
                        {
                            // 쓰러지기 직전 보낸 이동은 서버가 지웠을 수 있다: 서버는 다음 걸음을 이 좌표에서 잰다.
                            (_x, _y, _hp) = (rx, ry, rhp);
                        }
                        else if (_units.TryGetValue(revived, out var unit))
                        {
                            (unit.X, unit.Y, unit.Hp) = (rx, ry, rhp);
                        }
                    }

                    break;

                case PacketId.Z2CTaskResult:
                    if (Packets.TryReadTaskResult(packet.BodyBytes, out var errorCode, out var requestPacketId,
                        out var tasks))
                    {
                        OnTaskResult(errorCode, requestPacketId, tasks);
                    }

                    break;
            }
        }
    }

    private void OnEnterZone(Int64 playerId, UInt32 zoneId)
    {
        _mpOrder.Reset(zoneId);
        if (!HasEntered)
        {
            HasEntered = true;
            Interlocked.Increment(ref Stats.Entered);
            (_x, _y) = ZoneLayout.CenterOf(zoneId);
            PickWanderTarget();
        }
        else if (zoneId != _zoneId)
        {
            Interlocked.Increment(ref Stats.Handoffs);
        }

        if (!_hasArrived && BotReadiness.IsArrivalOnEnter(options.Mode, options.HomeZone, enteredZone: zoneId))
        {
            Volatile.Write(ref _hasArrived, true);
        }

        _myId = playerId;
        _zoneId = zoneId;
        _units.Clear();
        _pickupSentTimes.Clear();
        _moveAcks.Clear();
        // _pendingPickupTimes 는 비우지 않는다: 떠난 존에 보낸 줍기도 결과가 온다(거절로). 비우면 그 결과가 새 존의 줍기와 짝지어진다.
        _lastSelfConfirmAt = Now;
        Send(PacketId.C2ZMove, Packets.Move(_x, _y));
    }

    private void OnTaskResult(Int32 errorCode, UInt16 requestPacketId, Packets.TaskRecord[] tasks)
    {
        // 요청 번호 0 = 서버가 먼저 한 작업(처치 즉시 지급 등). DB 에 들어간 값이라 줍기처럼 덮되(check-db 대조) 줍기 지연 짝에는 넣지 않는다.
        if (requestPacketId == 0)
        {
            if (errorCode == 0)
            {
                ApplyGains(tasks, isGranted: true);
            }

            return;
        }

        if (requestPacketId != (UInt16)PacketId.C2ZPickup)
        {
            return;
        }

        // 순서대로 짝짓는다: 같은 봇의 줍기는 한 레인에서 순서대로 처리되고 요청마다 결과가 하나 온다.
        // _pickupSentTimes 로 짝짓지 않는다 -- 룻이 사라지면 지워지고 다시 보내면 덮인다.
        while (_pendingPickupTimes.TryPeek(out var stale) && Now - stale > PickupLostSeconds)
        {
            _pendingPickupTimes.Dequeue();
            Interlocked.Increment(ref Stats.PickupsLost);
        }

        if (_pendingPickupTimes.TryDequeue(out var sentAt) && Stats.IsMeasuring)
        {
            Stats.AddPickupLatency(TimeSpan.FromSeconds(Now - sentAt));
        }

        if (errorCode != 0)
        {
            Stats.Count(Stats.PickupRejectCodes, errorCode);
            return;
        }

        ApplyGains(tasks, isGranted: false);
    }

    private void TrackMove() => _moveAcks.Track(_x, _y, Stopwatch.GetTimestamp());

    private void MatchMoveAck(float x, float y, Int64 receivedAt)
    {
        if (!_moveAcks.TryMatch(x, y, out var sentAt) || !Stats.IsSentInMeasureWindow(sentAt))
        {
            return;
        }

        if (Stats.IsMeasuring)
        {
            Stats.MoveAckLatency.Add(LatencyStamp.ElapsedMs(sentAt, receivedAt));
        }
        else
        {
            Interlocked.Increment(ref Stats.MoveAcksUnacked);
        }
    }

    private static void CountDroppedMove(Int64 sentAt, MoveAckDrop reason)
    {
        if (!Stats.IsSentInMeasureWindow(sentAt))
        {
            return;
        }

        if (!Stats.IsMeasuring)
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

    private void ApplyGains(Packets.TaskRecord[] tasks, bool isGranted)
    {
        foreach (var task in tasks)
        {
            if (_bag.TryApply(task, out var stack, out var isRemoved))
            {
                Items[stack.TemplateId] = _bag.CountOf(stack.TemplateId);
                if (!isRemoved)
                {
                    Interlocked.Increment(ref isGranted ? ref Stats.GrantedItems : ref Stats.PickedItems);
                }

                continue;
            }

            switch (task.Kind)
            {
                case TaskKinds.CurrencyUpdate when TaskKinds.TryReadCurrencyUpdate(task, out var currency, out _)
                                                   && currency.Type == CurrencyType.Gold:
                    Gold = currency.Amount;
                    Interlocked.Increment(ref isGranted ? ref Stats.GrantedGold : ref Stats.PickedGold);
                    break;
                case TaskKinds.LevelUpdate when TaskKinds.TryReadLevelUpdate(task, out var level, out _):
                    // 절대값(DB 에 쓴 값) -- 더하지 않고 덮는다
                    Level = level;
                    Interlocked.Increment(ref Stats.ExpGrants);
                    break;
            }
        }
    }

    private void Act()
    {
        var now = Now;
        if (_hp <= 0)
        {
            // 쓰러진 동안은 서버가 이동을 받지 않는다(STALL 로 세지 않게)
            _movingSince = -1;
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

        if (_cast.IsCasting(now))
        {
            // STALL 로 세지 않게(시전 중엔 서 있다)
            _movingSince = -1;
            TryPickup(now);
            return;
        }

        var (goalX, goalY, stopAt) = ChooseGoal();
        if (Chase.Step(_x, _y, goalX, goalY, stopAt, _class.MoveSpeed * (float)TickSeconds) is { } next)
        {
            _x = Math.Clamp(next.X, WorldEdgeInset, ZoneLayout.WorldMaxX - WorldEdgeInset);
            _y = Math.Clamp(next.Y, WorldEdgeInset, ZoneLayout.WorldMaxY - WorldEdgeInset);
            Send(PacketId.C2ZMove, Packets.Move(_x, _y));
            TrackMove();
            Interlocked.Increment(ref Stats.MovesSent);
            _lastMoveSentAt = now;
            _lastStepAt = now;
            if (_movingSince < 0)
            {
                _movingSince = now;
            }
        }
        else
        {
            _movingSince = -1;
            if (now - _lastMoveSentAt > 1.0)
            {
                // 서 있어도 가끔 좌표를 다시 알린다(클라이언트의 하트비트와 같다).
                Send(PacketId.C2ZMove, Packets.Move(_x, _y));
                _lastMoveSentAt = now;
            }
        }

        TryAttack(now);
        TryPickup(now);

        if (options.IsChatEnabled && now >= _nextChatAt)
        {
            _nextChatAt = now + ChatIntervalMinSeconds + _random.NextDouble() * ChatIntervalJitterSeconds;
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
        if (Chase.Step(_x, _y, goalX, goalY, 0f, _class.MoveSpeed * (float)TickSeconds) is not { } next)
        {
            return false;
        }

        _x = Math.Clamp(next.X, WorldEdgeInset, ZoneLayout.WorldMaxX - WorldEdgeInset);
        _y = Math.Clamp(next.Y, WorldEdgeInset, ZoneLayout.WorldMaxY - WorldEdgeInset);
        SendMove(now);
        return true;
    }

    private void SendMove(double now)
    {
        Send(PacketId.C2ZMove, Packets.Move(_x, _y));
        TrackMove();
        Interlocked.Increment(ref Stats.MovesSent);
        _lastMoveSentAt = now;
        _lastStepAt = now;
        if (_movingSince < 0)
        {
            _movingSince = now;
        }
    }

    // 채팅은 존 전체라 모두가 받는다 -- 받는 봇이 지연을 잰다.
    private void ActGather(double now)
    {
        var (gx, gy) = options.GatherAt;
        var isFar = MathF.Sqrt(((_x - gx) * (_x - gx)) + ((_y - gy) * (_y - gy))) > GatherRadius;
        if (!isFar && !_hasArrived)
        {
            Volatile.Write(ref _hasArrived, true);
        }

        if (isFar)
        {
            WalkToward(gx, gy, now);
        }
        else if (now - _lastMoveSentAt >= GatherMoveSeconds)
        {
            var angle = _random.NextDouble() * Math.PI * 2;
            var radius = _random.NextDouble() * GatherRadius;
            _x = gx + (float)(Math.Cos(angle) * radius);
            _y = gy + (float)(Math.Sin(angle) * radius);
            SendMove(now);
        }
        else
        {
            _movingSince = -1;
        }

        if (now >= _nextChatAt)
        {
            _nextChatAt = now + GatherChatSeconds;
            Send(PacketId.C2ZChat, Packets.Chat(LatencyStamp.Make(Stopwatch.GetTimestamp())));
            Interlocked.Increment(ref Stats.Chats);
        }
    }

    /// <summary>CenterY = 첫 존 세로 가운데.</summary>
    public static (UInt32 West, UInt32 East, float BoundaryX, float CenterY) HandoffBoundary()
    {
        var west = ZoneLayout.Ids[0];
        var (cx, cy) = ZoneLayout.CenterOf(west);
        var boundaryX = ZoneLayout.MinXOf(west) + ZoneLayout.ZoneSize;
        return (west, ZoneLayout.ZoneIdOf(boundaryX + 1, cy), boundaryX, cy);
    }

    private void ActHandoff(double now)
    {
        var lostBefore = _handoff.Lost;
        _handoff.Expire(Stopwatch.GetTimestamp());
        var (_, _, boundaryX, centerY) = HandoffBoundary();
        var isEastSide = (Int64)(RunClock.Elapsed.TotalSeconds / options.HandoffEvery) % 2 == 1;
        var goalX = boundaryX + (isEastSide ? HandoffMargin : -HandoffMargin);
        var goalY = centerY + ((index * HandoffSpreadStep) % HandoffSpreadCount) - HandoffSpreadHalf;
        var before = ZoneLayout.ZoneIdOf(_x, _y);
        if (!WalkToward(goalX, goalY, now))
        {
            if (!_hasArrived)
            {
                Volatile.Write(ref _hasArrived, true);
            }

            _movingSince = -1;
            if (now - _lastMoveSentAt > 1.0)
            {
                SendMove(now);
                _movingSince = -1;
            }
        }
        else if (ZoneLayout.ZoneIdOf(_x, _y) != before && ZoneLayout.ZoneIdOf(_x, _y) != _zoneId)
        {
            // 표 = 들어갈 존(입장 통지의 존과 짝짓는다).
            _handoff.Start(Stopwatch.GetTimestamp(), ZoneLayout.ZoneIdOf(_x, _y));
        }

        if (_handoff.Lost != lostBefore && Stats.IsMeasuring)
        {
            Interlocked.Add(ref Stats.HandoffsLost, _handoff.Lost - lostBefore);
        }
    }

    private (float X, float Y, float StopAt) ChooseGoal()
    {
        // 가는 길의 몬스터를 쫓으면 그 자리에 바로 다시 서는 몬스터(학살 숲)에 묶여 --home-zone 에 닿지 못한다.
        if (ShouldWaitForHomeZone && !_hasArrived)
        {
            if (MathF.Abs(_targetX - _x) + MathF.Abs(_targetY - _y) < 2f)
            {
                PickWanderTarget();
            }

            return (_targetX, _targetY, 0f);
        }

        if (Nearest(UnitKind.Loot, LootDetourRange) is { } loot)
        {
            return (loot.X, loot.Y, LootStopDistance);
        }

        if (Nearest(UnitKind.Monster, MonsterChaseRange) is { } monster)
        {
            return (monster.X, monster.Y, Chase.StopDistance(_class.BasicAttack.Range));
        }

        if (MathF.Abs(_targetX - _x) + MathF.Abs(_targetY - _y) < 2f)
        {
            PickWanderTarget();
        }

        return (_targetX, _targetY, 0f);
    }

    private void PickWanderTarget()
    {
        // 대부분은 지금 존(--home-zone 이면 그 존) 안에서, 가끔은 월드 아무 곳(존 이동·핸드오프가 일어난다).
        // --home-zone 은 그 존에 처음 들어갈 때까지 곧장 간다: 도중에 월드 아무 곳을 고르면 준비(전원 도착)가 늦어진다.
        var isHeadingHome = ShouldWaitForHomeZone && !_hasArrived;
        if (!isHeadingHome && _random.NextDouble() < options.CrossZoneChance)
        {
            _targetX = (float)(_random.NextDouble() * ZoneLayout.WorldMaxX);
            _targetY = (float)(_random.NextDouble() * ZoneLayout.WorldMaxY);
        }
        else
        {
            var zone = options.HomeZone != 0 ? options.HomeZone : ZoneLayout.IsValid(_zoneId) ? _zoneId
                : ZoneLayout.ZoneIdOf(_x, _y);
            _targetX = ZoneLayout.MinXOf(zone) + WanderZoneMargin
                + (float)(_random.NextDouble() * (ZoneLayout.ZoneSize - 2 * WanderZoneMargin));
            _targetY = ZoneLayout.MinYOf(zone) + WanderZoneMargin
                + (float)(_random.NextDouble() * (ZoneLayout.ZoneSize - 2 * WanderZoneMargin));
        }
    }

    private (Int64 Id, float X, float Y, float Distance)? Nearest(UnitKind kind, float within,
        bool shouldIncludeOtherZones = false)
    {
        (Int64, float, float, float)? best = null;
        var bestDistance = within;
        foreach (var (unitId, unit) in _units)
        {
            if (unit.Kind != kind
                || (kind == UnitKind.Monster
                    && (unit.Hp <= 0 || IgnoredMonsterTemplates.Contains((Int32)unit.Variant))))
            {
                continue;
            }

            // 경계 너머 몬스터는 쫓지 않는다(따라가면 존을 넘는다). 때리기는 한다(서버가 고스트로 판정해 경계 타격으로 넘긴다).
            if (kind == UnitKind.Monster && !shouldIncludeOtherZones && ZoneLayout.ZoneIdOf(unit.X, unit.Y) != _zoneId)
            {
                continue;
            }

            var distance = MathF.Sqrt(((unit.X - _x) * (unit.X - _x)) + ((unit.Y - _y) * (unit.Y - _y)));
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
        var last = options.Skills == "basic" ? 0 : _class.Skills.Count - 1;
        for (var index = last; index >= 0; index--)
        {
            var skill = _class.Skills[index];
            // MP 가 모자란 기술은 건너뛴다(서버가 NotEnoughMp 로 거절한다). 기본 공격은 0 이라 늘 남는다.
            if (skill.MpCost > _mp)
            {
                continue;
            }

            // 반사 처치는 대상이 없어 몬스터가 ReflectNear 안에 있을 때만 켠다.
            if (skill.IsSelf)
            {
                if (SelfSkillCooldown.CanSend(_cast.IsCasting(now), now, _skillReadyTimes[index])
                    && Nearest(UnitKind.Monster, ReflectNear) is not null)
                {
                    _skillReadyTimes[index] =
                        _selfSkill.OnSent(skill.Id, index, _skillReadyTimes[index], now, skill.Cooldown);
                    Send(PacketId.C2ZAttack, Packets.Attack(0, skill.Id));
                    Interlocked.Increment(ref Stats.Attacks);
                    // ReflectsUsed 는 여기가 아니라 EffectStart 에서 센다
                    return;
                }

                continue;
            }

            // 시전 기술은 서 있을 때만 -- 막 멈춘 직후엔 마지막 이동 요청이 다음 서버 틱에 들어가 시전이 취소된다.
            var isWalking = _movingSince >= 0 || now - _lastStepAt < StandStillBeforeCast;
            if (now < _skillReadyTimes[index] || (skill.CastMs > 0 && isWalking) ||
                Nearest(UnitKind.Monster, skill.Range, shouldIncludeOtherZones: true) is not { } target)
            {
                continue;
            }

            _skillReadyTimes[index] = AttackCooldown.OnSent(now, skill.Cooldown);
            _cast.OnSent(skill, now);
            Send(PacketId.C2ZAttack, Packets.Attack(skill.NeedsTarget ? target.Id : 0, skill.Id));
            Interlocked.Increment(ref Stats.Attacks);
            return;
        }
    }

    private void OnSkillNotify(Packets.Z2CSkillNotify notify)
    {
        if (notify.Caster == _myId)
        {
            if (notify.Phase == SkillPhase.CastStart)
            {
                _cast.OnCastStart(notify.DurationMs, Now);
            }
            else if (notify.Phase == SkillPhase.CastCancel)
            {
                _cast.OnCastCancel();
                Interlocked.Increment(ref Stats.CastsCanceled);
            }
            else if (notify.Phase == SkillPhase.EffectStart
                && _selfSkill.OnEffectStart(notify.Skill, Now) is { } confirmed)
            {
                // 쿨다운은 받은 시각부터(서버보다 먼저 끝나지 않게)
                _skillReadyTimes[confirmed.Slot] = confirmed.ReadyAt;
                Interlocked.Increment(ref Stats.ReflectsUsed);
            }

            return;
        }

        _warnings.OnNotify(notify.Caster, notify.Skill, notify.Target, notify.Phase, notify.DurationMs, Now);
    }

    // 예고를 먼저 받았으면 그만큼 미리 본 것이다(화면 동기 측정).
    private void CountWarned(Int64 attacker, Int64 target, Byte skill)
    {
        Interlocked.Increment(ref Stats.OthersAttacks);
        if (_warnings.OnResult(attacker, skill, target, Now) is { } lead)
        {
            Interlocked.Increment(ref Stats.WarnedAttacks);
            Interlocked.Add(ref Stats.LeadSumMs, (Int64)(lead * MsPerSecond));
        }
    }

    private void TryPickup(double now)
    {
        const float reach = Pickup.Range - 0.5f;
        foreach (var (unitId, unit) in _units)
        {
            if (unit.Kind != UnitKind.Loot)
            {
                continue;
            }

            var dx = unit.X - _x;
            var dy = unit.Y - _y;
            if ((dx * dx) + (dy * dy) > reach * reach
                || now - _pickupSentTimes.GetValueOrDefault(unitId, PickupNeverSentAt) < PickupResendSeconds)
            {
                continue;
            }

            _pickupSentTimes[unitId] = now;
            _pendingPickupTimes.Enqueue(now);
            Send(PacketId.C2ZPickup, Packets.Pickup(unitId));
            Interlocked.Increment(ref Stats.PickupsSent);
        }
    }
}
