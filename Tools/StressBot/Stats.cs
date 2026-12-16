using System.Collections.Concurrent;

namespace StressBot;

// 봇마다 자기 Task 에서 Interlocked 로 더하고 보고 루프가 읽는다.
public static class Stats
{
    public static Int64 Connected;
    public static Int64 LoggedIn;
    public static Int64 Entered;
    public static Int64 Handoffs;
    // 시한 안에 입장 통지가 없었거나 다음 넘기가 먼저 온 수(handoffMs 에서 뺐다)
    public static Int64 HandoffsLost;
    public static Int64 Disconnected;
    public static Int64 LoginRetries;
    // 측정 구간에 보냈는데 moveAckMs 에 들어가지 않은 이동(이유별). Expired·Unacked 가 0이 아니면 moveAckMs 는 큰 지연이 빠져 작게 나왔다.
    // 서버가 한 틱에 합침(지연 아님)
    public static Int64 MoveAcksMerged;
    // 측정 중 존 이동·서버 보정·끊김으로 비움
    public static Int64 MoveAcksCleared;
    // 측정 중 Bot.MoveAckExpireSeconds 넘게 확인 없음
    public static Int64 MoveAcksExpired;
    // 측정 끝까지 확인 못 받음
    public static Int64 MoveAcksUnacked;
    // 0이 아니면 그 실행의 pickupMs 는 짧게 섞였을 수 있다
    public static Int64 PickupsLost;
    public static Int64 PacketsIn;
    public static Int64 PacketsOut;
    public static Int64 PingsSent;
    // 헤더 포함
    public static Int64 BytesIn;
    // 남이 친 것 포함
    public static Int64 AttackNotifies;
    // 남의 것 포함
    public static Int64 SkillNotifies;
    public static Int64 CastsCanceled;
    public static Int64 OthersAttacks;
    // 그중 예고(시전·투사체 통지)를 먼저 받은 수
    public static Int64 WarnedAttacks;
    // WarnedAttacks 로 나눠 평균
    public static Int64 LeadSumMs;
    public static Int64 MovesSent;
    // 서버가 거절해 되돌린 내 이동(Z2CMoveCorrect). 정상 봇은 0 이어야 한다(zone.cfg move.* 기본값의 근거)
    public static Int64 MoveCorrected;
    public static Int64 Attacks;
    public static Int64 Hits;
    public static Int64 Kills;
    public static Int64 Deaths;
    // Cooldown 은 빼고
    public static Int64 AttackRejected;
    // 보낸 시각 기준 쿨다운이 지연 차이만큼 서버보다 먼저 끝난 것
    public static Int64 AttackCooldownRejected;
    public static Int64 LootsSeen;
    public static Int64 PickupsSent;
    public static Int64 PickedGold;
    public static Int64 PickedItems;
    // 금액이 아니라 횟수
    public static Int64 GrantedGold;
    public static Int64 GrantedItems;
    public static Int64 ExpGrants;
    public static Int64 LevelUps;
    // 보낸 수가 아니라 서버 EffectStart 통지 수
    public static Int64 ReflectsUsed;
    // 서버가 나를 민 공격 통지(knockTo)를 받아 되보낸 수
    public static Int64 KnockedSelf;
    // 내 공격 통지의 기술이 자기 효과이고 대상 HP 0
    public static Int64 ReflectKills;
    public static Int64 Chats;
    public static Int64 StampedChatsIn;

    // 받은 시각은 수신 Task 가 찍은 값이라 봇의 0.1초 처리 주기에 뭉툭해지지 않는다.
    public static readonly GameClient.Net.LatencyStats ChatLatency = new();
    public static readonly GameClient.Net.LatencyStats HandoffLatency = new();
    // 이동 보냄 -> 같은 좌표의 자기 이동 통지
    public static readonly GameClient.Net.LatencyStats MoveAckLatency = new();

    // 서버 로그와 같은 형식(로컬 시각)이어야 Scripts/perf.ps1 이 서버 [Perf] 줄을 측정 구간으로 자른다.
    public const string TimeFormat = "yyyy-MM-dd HH:mm:ss.fff";
    // 집계 줄 맨 앞 경과 초의 칸 너비
    public const Int32 SecondsColumnWidth = 4;
    private const double UsPerMs = 1000.0;
    // Stopwatch 틱
    private static Int64 s_measureStartedAt;
    private static Int64 s_measureEndedAt;
    private static Int32 s_measuring;

    public static bool IsMeasuring => Volatile.Read(ref s_measuring) == 1;

    /// <summary>보낸 시각을 실은 표본(gather 채팅)이 준비 중에 보낸 것이면 뺀다.</summary>
    public static bool IsInMeasureWindow(Int64 sentTimestamp) =>
        IsMeasuring && sentTimestamp >= Interlocked.Read(ref s_measureStartedAt);

    /// <summary>측정이 끝난 뒤에도 그 구간에 보낸 것인지 본다(IsInMeasureWindow 는 끝나면 거짓).</summary>
    public static bool IsSentInMeasureWindow(Int64 sentTimestamp)
    {
        var started = Interlocked.Read(ref s_measureStartedAt);
        return started != 0 && sentTimestamp >= started
            && (IsMeasuring || sentTimestamp <= Interlocked.Read(ref s_measureEndedAt));
    }

    // Kills 는 실행 전체 누적이라 준비·끝맺음 몫이 섞인다. 측정 구간 처치는 두 시점 값의 차이로 낸다.
    private static Int64 s_killsAtMeasureStart;

    public static void MarkMeasureStart()
    {
        Interlocked.Exchange(ref s_killsAtMeasureStart, Interlocked.Read(ref Kills));
        Interlocked.Exchange(ref s_measureStartedAt, System.Diagnostics.Stopwatch.GetTimestamp());
        Volatile.Write(ref s_measuring, 1);
        Console.WriteLine(
            $"[stress] measure-start " +
            $"{DateTime.Now.ToString(TimeFormat, System.Globalization.CultureInfo.InvariantCulture)}");
    }

    /// <summary>여러 번 불러도 끝 줄은 한 번.</summary>
    public static void MarkMeasureEnd()
    {
        // 끝 시각을 먼저 쓴다: IsMeasuring 이 거짓인 것을 본 쪽이 IsSentInMeasureWindow 에서 끝 시각도 보게.
        var endedAt = System.Diagnostics.Stopwatch.GetTimestamp();
        if (Volatile.Read(ref s_measuring) != 1)
        {
            return;
        }

        Interlocked.CompareExchange(ref s_measureEndedAt, endedAt, 0);
        if (Interlocked.Exchange(ref s_measuring, 0) != 1)
        {
            return;
        }

        var kills = Interlocked.Read(ref Kills) - Interlocked.Read(ref s_killsAtMeasureStart);
        var seconds =
            System.Diagnostics.Stopwatch.GetElapsedTime(Interlocked.Read(ref s_measureStartedAt)).TotalSeconds;
        Console.WriteLine(
            $"[stress] measure-end " +
            $"{DateTime.Now.ToString(TimeFormat, System.Globalization.CultureInfo.InvariantCulture)}");
        Console.WriteLine($"[stress] 측정 구간 처치 {kills}마리, {seconds:F1}초, 초당 {kills / seconds:F1}");
    }

    // 보고 루프 하나만 쓴다(Interlocked 없음).
    public static double MaxSilentSeconds;

    // EErrorCode -> 수
    public static readonly ConcurrentDictionary<Int32, Int64> PickupRejectCodes = new();

    public static readonly ConcurrentDictionary<string, Int64> Classes = new();

    public static readonly ConcurrentDictionary<string, Int64> CloseReasons = new();

    // 기술 번호 -> 보낸 수 / 내 공격 통지(맞힘) 수
    public static readonly ConcurrentDictionary<Int32, Int64> SkillSendCounts = new();

    public static readonly ConcurrentDictionary<Int32, Int64> SkillHitCounts = new();

    // AttackReject 이름 -> 수(Cooldown 포함)
    public static readonly ConcurrentDictionary<string, Int64> AttackRejectCounts = new();

    // EMoveReject 이름 -> 수
    public static readonly ConcurrentDictionary<string, Int64> MoveCorrectReasons = new();

    // BASIC 레인이 멈추면 줍기 지연이 먼저 늘어난다.
    private static Int64 s_pickupLatencyTotalUs;
    private static Int64 s_pickupLatencyCount;
    private static Int64 s_pickupLatencyMaxUs;

    public static void AddPickupLatency(TimeSpan elapsed)
    {
        var us = (Int64)elapsed.TotalMicroseconds;
        Interlocked.Add(ref s_pickupLatencyTotalUs, us);
        Interlocked.Increment(ref s_pickupLatencyCount);
        Int64 max;
        while (us > (max = Interlocked.Read(ref s_pickupLatencyMaxUs))
               && Interlocked.CompareExchange(ref s_pickupLatencyMaxUs, us, max) != max)
        {
        }
    }

    /// <summary>지난 호출 이후 값. 읽으면 0으로 돌린다.</summary>
    public static (double AvgMs, double MaxMs, Int64 Count) TakePickupLatency()
    {
        var total = Interlocked.Exchange(ref s_pickupLatencyTotalUs, 0);
        var count = Interlocked.Exchange(ref s_pickupLatencyCount, 0);
        var max = Interlocked.Exchange(ref s_pickupLatencyMaxUs, 0);
        return (count > 0 ? total / UsPerMs / count : 0, max / UsPerMs, count);
    }

    public static void Count<TKey>(ConcurrentDictionary<TKey, Int64> map, TKey key)
        where TKey : notnull => map.AddOrUpdate(key, 1, (_, value) => value + 1);
}
