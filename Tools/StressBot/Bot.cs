using System.Diagnostics;
using GameClient.Net;

namespace StressBot;

/// <summary>
/// 봇 하나 = 접속 하나. 멈춤 감지는 자기 이동 확인(TICK 레인이 확정)으로 한다 -- Echo 는 LB 스레드가 바로 돌려주므로
/// 레인이 교착해도 와서 기준이 못 된다.
/// </summary>
public sealed partial class Bot(Int32 index, string name, Options options)
{
    private const double TickSeconds = 0.1;
    private const float LootDetourRange = 25f;
    private const float MonsterChaseRange = 30f;
    private const float ReflectNear = 10f;
    // 기술이 닿는 거리보다 이만큼 안쪽 대상에만 쓴다(봇이 본 위치는 서버보다 늦다, BotServer BotBrain kRangeMargin 과 같다)
    private const float AimRangeMargin = 0.5f;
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
    // 마지막 퀵슬롯 기술 뒤에 친 기본 공격 수(SkillPicker 의 퀵슬롯 차례)
    private Int32 _basicsSinceQuick;
    // ClassSpec.Skills 와 같은 번호(기본 공격 단계 + 퀵슬롯 기술)
    private readonly double[] _skillReadyTimes = new double[ClassTable.MaxBasicSkills + ClassTable.MaxSkills];
    private readonly SkillWarnings _warnings = new();
    // 시전 중엔 서서 기다린다(움직이면 서버가 취소한다)
    private readonly CastLock _cast = new(CastLockMarginSeconds);
    private const double CastLockMarginSeconds = 0.1;
    // 돌진을 보낸 뒤 이 전엔 걷지 않는다: 서버가 옮긴 자리(Move 통지)를 되보낼 때까지 서버는 이동을 버린다. 통지·거절이 오면 바로 푼다.
    // 상한 = Zone 보정 기다림(MoveComponent::kCorrectionWait 1초, BotServer kLungeMoveWait 와 같다).
    private double _lungeMoveWaitUntil;
    private Byte _lungeSkill;
    private const double LungeMoveWaitSeconds = 1.0;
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
                if (_loginRetry.TryTakeResend(Now))
                {
                    Send(PacketId.C2WLogin, Packets.Login(name, options.Password, _wanted.Id));
                    Interlocked.Increment(ref Stats.LoginRetries);
                }

                // 서버는 로그인 전에도 13초 무패킷이면 끊는다(keepalive.timeout_ms).
                if (_ping is { } ping && ping.TryTakePing(Now, isInZone: HasEntered))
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
                    ReceiveLogin(packet);
                    break;

                case PacketId.Z2CEnterZoneNotify:
                    ReceiveEnterZone(packet);
                    break;

                case PacketId.Z2CMoveNotify:
                    ReceiveMoves(packet);
                    break;

                case PacketId.Z2CMoveCorrect:
                    ReceiveMoveCorrect(packet);
                    break;

                case PacketId.Z2CUnitAppear:
                    ReceiveUnitAppear(packet);
                    break;

                case PacketId.Z2CUnitDisappear:
                    ReceiveUnitDisappear(packet);
                    break;

                case PacketId.Z2CChatNotify:
                    ReceiveChat(packet);
                    break;

                case PacketId.Z2CSkillNotify:
                    ReceiveSkillNotify(packet);
                    break;

                case PacketId.Z2CAttackNotify:
                    ReceiveAttackNotify(packet);
                    break;

                case PacketId.Z2CAttackRejected:
                    ReceiveAttackRejected(packet);
                    break;

                case PacketId.Z2CMpNotify:
                    ReceiveMpNotify(packet);
                    break;

                case PacketId.Z2CHpNotify:
                    ReceiveHpNotify(packet);
                    break;

                case PacketId.Z2CLevelUpNotify:
                    ReceiveLevelUp(packet);
                    break;

                case PacketId.Z2CRespawnNotify:
                    ReceiveRespawn(packet);
                    break;

                case PacketId.Z2CTaskResult:
                    ReceiveTaskResult(packet);
                    break;
            }
        }
    }
}
