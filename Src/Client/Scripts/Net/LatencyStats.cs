namespace GameClient.Net;

/// <summary>
/// 고정 크기 히스토그램이다: 표본을 List 에 담으면 gather 300봇 x 300초에 약 1,350만 개(108MB)라 할당·GC 멈춤이 재려는 지연을 부풀린다.
/// 칸 폭이 값의 1/128 이하라 백분위 오차는 0.8% 이하다(서버 Core::LatencyHistogram 과 같은 모양, 칸 폭만 16 → 128).
/// 백분위는 nearest-rank 표본이 든 칸의 위쪽 경계("P99 는 이 값 이하")이고 최대보다 크게 말하지 않는다. 평균·최대·개수는 1us 단위로 정확하다.
/// Add 는 여러 수신 Task 가 잠금 없이 원자 더하기만 하고, Take·Total 은 잠금 하나로 서로를 지킨다.
/// Take 와 겹친 Add 하나는 칸과 합이 서로 다른 구간에 갈 수 있다(서버 히스토그램과 같다).
/// </summary>
public sealed class LatencyStats
{
    public readonly record struct Summary(Int64 Count, double AvgMs, double P50Ms, double P99Ms, double MaxMs)
    {
        public static readonly Summary Empty = new(0, 0, 0, 0, 0);

        public override string ToString() => $"n={Count} avg={AvgMs:F1} p50={P50Ms:F1} p99={P99Ms:F1} max={MaxMs:F1}";
    }

    // 구간 하나를 2^7 = 128칸으로
    public const Int32 SubBucketBits = 7;
    public const Int32 SubBucketCount = 1 << SubBucketBits;
    // 2^36us(약 19시간)보다 큰 값은 마지막 칸
    public const Int32 MaxBits = 36;
    public const Int32 BucketCount = (MaxBits - SubBucketBits + 1) * SubBucketCount;

    private const double UsPerMs = 1000.0;
    private const Int32 UInt64HighBitIndex = 63;
    private const double P50 = 0.50;
    private const double P99 = 0.99;

    // 지난 Take 이후(Add 가 원자 더하기)
    private readonly Int64[] _windowBuckets = new Int64[BucketCount];
    private Int64 _windowSumUs;
    private Int64 _windowMaxUs;

    private readonly object _totalLock = new();
    // 지난 Take 까지 꺼낸 것의 합(_totalLock)
    private readonly Int64[] _totalBuckets = new Int64[BucketCount];
    private Int64 _totalSumUs;
    private Int64 _totalMaxUs;

    public void Add(double ms)
    {
        var us = ms > 0 ? (Int64)Math.Round(ms * UsPerMs) : 0;
        Interlocked.Increment(ref _windowBuckets[BucketOf(us)]);
        Interlocked.Add(ref _windowSumUs, us);
        var max = Volatile.Read(ref _windowMaxUs);
        while (us > max)
        {
            var seen = Interlocked.CompareExchange(ref _windowMaxUs, us, max);
            if (seen == max)
            {
                break;
            }

            max = seen;
        }
    }

    /// <summary>지난 호출 이후 구간의 요약. 읽으면 구간을 비운다(전체 요약에는 남는다).</summary>
    public Summary Take()
    {
        var buckets = new Int64[BucketCount];
        Int64 sum;
        Int64 max;
        lock (_totalLock)
        {
            for (var index = 0; index < BucketCount; index++)
            {
                buckets[index] = Interlocked.Exchange(ref _windowBuckets[index], 0);
                _totalBuckets[index] += buckets[index];
            }

            sum = Interlocked.Exchange(ref _windowSumUs, 0);
            max = Interlocked.Exchange(ref _windowMaxUs, 0);
            _totalSumUs += sum;
            _totalMaxUs = Math.Max(_totalMaxUs, max);
        }

        return Summarize(buckets, sum, max);
    }

    /// <summary>실행 전체 요약(꺼낸 구간 + 아직 꺼내지 않은 구간).</summary>
    public Summary Total()
    {
        var buckets = new Int64[BucketCount];
        Int64 sum;
        Int64 max;
        lock (_totalLock)
        {
            for (var index = 0; index < BucketCount; index++)
            {
                buckets[index] = _totalBuckets[index] + Volatile.Read(ref _windowBuckets[index]);
            }

            sum = _totalSumUs + Volatile.Read(ref _windowSumUs);
            max = Math.Max(_totalMaxUs, Volatile.Read(ref _windowMaxUs));
        }

        return Summarize(buckets, sum, max);
    }

    public static Int32 BucketOf(Int64 us)
    {
        if (us < SubBucketCount)
        {
            return (Int32)Math.Max(us, 0);
        }

        // floor(log2 us), 7 이상
        var exponent = UInt64HighBitIndex - System.Numerics.BitOperations.LeadingZeroCount((UInt64)us);
        if (exponent >= MaxBits)
        {
            return BucketCount - 1;
        }

        var group = exponent - SubBucketBits + 1;
        var sub = (Int32)(us >> (exponent - SubBucketBits)) - SubBucketCount;
        return group * SubBucketCount + sub;
    }

    public static Int64 UpperBoundOf(Int32 bucket)
    {
        if (bucket < SubBucketCount)
        {
            return bucket;
        }

        var group = bucket / SubBucketCount;
        var sub = bucket % SubBucketCount;
        // = exponent - SubBucketBits
        var shift = group - 1;
        var low = (Int64)(SubBucketCount + sub) << shift;
        return low + (1L << shift) - 1;
    }

    private static Summary Summarize(Int64[] buckets, Int64 sumUs, Int64 maxUs)
    {
        Int64 count = 0;
        foreach (var bucket in buckets)
        {
            count += bucket;
        }

        if (count == 0)
        {
            return Summary.Empty;
        }

        double PercentileMs(double p)
        {
            var rank = Math.Clamp((Int64)Math.Ceiling(p * count), 1, count);
            Int64 seen = 0;
            for (var index = 0; index < buckets.Length; index++)
            {
                seen += buckets[index];
                if (seen >= rank)
                {
                    return Math.Min(UpperBoundOf(index), maxUs) / UsPerMs;
                }
            }

            return maxUs / UsPerMs;
        }

        return new Summary(count, (double)sumUs / count / UsPerMs, PercentileMs(P50), PercentileMs(P99),
            maxUs / UsPerMs);
    }

    /// <summary>테스트가 히스토그램 값과 견줄 정확한 기준값(nearest-rank, 보간 없음). 0 &lt; p ≤ 1.</summary>
    public static double Percentile(IReadOnlyList<double> sortedValues, double p)
    {
        if (sortedValues.Count == 0)
        {
            return 0;
        }

        var rank = (Int32)Math.Ceiling(p * sortedValues.Count);
        return sortedValues[Math.Clamp(rank, 1, sortedValues.Count) - 1];
    }
}

/// <summary>
/// 채팅 본문에 실은 보낸 시각. 봇은 모두 한 프로세스라 <see cref="System.Diagnostics.Stopwatch"/> 시계가 같아
/// 받는 봇이 지금 시각에서 빼면 보낸 쪽 → 서버 → 받는 쪽 지연이 된다(프로토콜은 그대로).
/// </summary>
public static class LatencyStamp
{
    private const string Prefix = "t:";
    private const double MsPerSecond = 1000.0;

    public static string Make(Int64 timestamp) =>
        Prefix + timestamp.ToString(System.Globalization.CultureInfo.InvariantCulture);

    /// <summary>다른 채팅(사람, wander 모드 문구)은 false.</summary>
    public static bool TryRead(string text, out Int64 timestamp)
    {
        timestamp = 0;
        return text.StartsWith(Prefix, StringComparison.Ordinal)
               && Int64.TryParse(text.AsSpan(Prefix.Length), System.Globalization.NumberStyles.None,
                                System.Globalization.CultureInfo.InvariantCulture, out timestamp);
    }

    public static double ElapsedMs(Int64 sentTimestamp, Int64 nowTimestamp) =>
        (nowTimestamp - sentTimestamp) * MsPerSecond / System.Diagnostics.Stopwatch.Frequency;
}

/// <summary>
/// 부하 봇 handoff(경계를 넘는 이동 → 새 존 입장 통지) 지연. 응답 없는 요청이 다음 지연을 부풀리지 않게 새 요청·시한이 앞 요청을 "응답 없음"으로 버린다.
/// 짝(같은 표 = 들어갈 존 id, 보낸 뒤에 받음)이 맞는 응답만 센다: 덮어쓴 앞 요청의 늦은 응답이 새 지연(짧게, 최악 음수)으로 잡히지 않게.
/// 시각은 <see cref="System.Diagnostics.Stopwatch"/> 틱. 전제: 한 스레드(봇 하나의 Task)만 쓴다.
/// </summary>
public sealed class PendingLatency(Int64 timeoutTicks)
{
    // 0 = 기다리는 것 없음
    private Int64 _sentAt;
    // 기다리는 요청의 표(handoff = 들어갈 존 id)
    private Int64 _tag;

    /// <summary>응답 없이 버린 요청 수.</summary>
    public Int64 Lost { get; private set; }

    public bool IsPending => _sentAt != 0;

    /// <summary>앞 요청이 아직 남아 있으면 응답 없음으로 센다.</summary>
    public void Start(Int64 now, Int64 tag = 0)
    {
        if (_sentAt != 0)
        {
            ++Lost;
        }

        _sentAt = now == 0 ? 1 : now;
        _tag = tag;
    }

    /// <summary>지연(ms). 짝이 아니면 null 이고 계속 기다린다.</summary>
    public double? Complete(Int64 receivedAt, Int64 tag = 0)
    {
        if (_sentAt == 0 || tag != _tag || receivedAt < _sentAt)
        {
            return null;
        }

        var elapsed = LatencyStamp.ElapsedMs(_sentAt, receivedAt);
        _sentAt = 0;
        return elapsed;
    }

    public bool TryExpire(Int64 now)
    {
        if (_sentAt == 0 || now - _sentAt < timeoutTicks)
        {
            return false;
        }

        _sentAt = 0;
        ++Lost;
        return true;
    }
}
