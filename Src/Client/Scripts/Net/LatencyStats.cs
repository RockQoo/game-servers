namespace GameClient.Net;

/// <summary>
/// 지연 표본(ms)을 모았다가 구간마다 P50·P99·최대를 낸다. 부하 봇 측정 모드(받는 쪽 채팅 지연, 존 이동 지연, 로그인 시간)가 쓴다.
///
/// **고정 크기 히스토그램**이다(12-07 2차 리뷰 C1-07): 표본을 List 에 모두 담으면 gather 300봇 x 300초에 표본이 약 1,350만 개
/// (108MB)라 봇 프로세스의 할당·GC 멈춤이 재려는 지연을 부풀린다. 값은 1us 단위로 세고, 칸은 128us 미만이면 값 하나에 한 칸,
/// 그 위는 2배씩 커지는 구간 하나를 128칸으로 나눈다(서버 Core::LatencyHistogram 과 같은 모양, 칸 폭만 16 → 128). 그래서 칸 폭이
/// 값의 1/128 이하이고 백분위 오차는 0.8% 이하다(ClientTests HistogramPercentilesStayWithinOnePercentOfExact). 2^36us(약 19시간)까지 칸으로
/// 가르고 그보다 큰 값은 마지막 칸이다. 칸 3,840개 x 8B x 2(구간·전체) = 약 60KB 로 정해져 있다.
///
/// 백분위는 가장 가까운 순위(nearest-rank): ceil(p x n) 번째 표본이 든 칸의 위쪽 경계("P99 는 이 값 이하"), 최대보다 크게 말하지 않는다.
/// 평균·최대·개수는 1us 단위로 정확하다. Add 는 잠금 없이 원자 더하기만 한다(여러 수신 Task 가 같이 더한다). Take·Total 은 잠금 하나로
/// 서로를 지킨다(5초마다 한 번 수준). Take 와 겹친 Add 하나는 칸과 합이 서로 다른 구간에 갈 수 있다(서버 히스토그램과 같다).
/// </summary>
public sealed class LatencyStats
{
    public readonly record struct Summary(long Count, double AvgMs, double P50Ms, double P99Ms, double MaxMs)
    {
        public static readonly Summary Empty = new(0, 0, 0, 0, 0);

        public override string ToString() => $"n={Count} avg={AvgMs:F1} p50={P50Ms:F1} p99={P99Ms:F1} max={MaxMs:F1}";
    }

    public const int SubBucketBits = 7;   // 구간 하나를 2^7 = 128칸으로
    public const int SubBucketCount = 1 << SubBucketBits;
    public const int MaxBits = 36;        // 2^36us 까지 칸으로 가른다
    public const int BucketCount = (MaxBits - SubBucketBits + 1) * SubBucketCount;

    private readonly long[] window_ = new long[BucketCount];   // 지난 Take 이후(Add 가 원자 더하기)
    private long windowSumUs_;
    private long windowMaxUs_;

    private readonly object totalLock_ = new();
    private readonly long[] total_ = new long[BucketCount];    // 지난 Take 까지 꺼낸 것의 합(totalLock_)
    private long totalSumUs_;
    private long totalMaxUs_;

    public void Add(double ms)
    {
        var us = ms > 0 ? (long)Math.Round(ms * 1000.0) : 0;
        Interlocked.Increment(ref window_[BucketOf(us)]);
        Interlocked.Add(ref windowSumUs_, us);
        var max = Volatile.Read(ref windowMaxUs_);
        while (us > max)
        {
            var seen = Interlocked.CompareExchange(ref windowMaxUs_, us, max);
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
        var buckets = new long[BucketCount];
        long sum;
        long max;
        lock (totalLock_)
        {
            for (var index = 0; index < BucketCount; index++)
            {
                buckets[index] = Interlocked.Exchange(ref window_[index], 0);
                total_[index] += buckets[index];
            }

            sum = Interlocked.Exchange(ref windowSumUs_, 0);
            max = Interlocked.Exchange(ref windowMaxUs_, 0);
            totalSumUs_ += sum;
            totalMaxUs_ = Math.Max(totalMaxUs_, max);
        }

        return Summarize(buckets, sum, max);
    }

    /// <summary>실행 전체 요약(꺼낸 구간 + 아직 꺼내지 않은 구간).</summary>
    public Summary Total()
    {
        var buckets = new long[BucketCount];
        long sum;
        long max;
        lock (totalLock_)
        {
            for (var index = 0; index < BucketCount; index++)
            {
                buckets[index] = total_[index] + Volatile.Read(ref window_[index]);
            }

            sum = totalSumUs_ + Volatile.Read(ref windowSumUs_);
            max = Math.Max(totalMaxUs_, Volatile.Read(ref windowMaxUs_));
        }

        return Summarize(buckets, sum, max);
    }

    /// <summary>값(us) → 칸 번호.</summary>
    public static int BucketOf(long us)
    {
        if (us < SubBucketCount)
        {
            return (int)Math.Max(us, 0);
        }

        var exponent = 63 - System.Numerics.BitOperations.LeadingZeroCount((ulong)us);   // floor(log2 us), 7 이상
        if (exponent >= MaxBits)
        {
            return BucketCount - 1;
        }

        var group = exponent - SubBucketBits + 1;
        var sub = (int)(us >> (exponent - SubBucketBits)) - SubBucketCount;
        return group * SubBucketCount + sub;
    }

    /// <summary>칸 번호 → 그 칸의 가장 큰 값(us).</summary>
    public static long UpperBoundOf(int bucket)
    {
        if (bucket < SubBucketCount)
        {
            return bucket;
        }

        var group = bucket / SubBucketCount;
        var sub = bucket % SubBucketCount;
        var shift = group - 1;   // = exponent - SubBucketBits
        var low = (long)(SubBucketCount + sub) << shift;
        return low + (1L << shift) - 1;
    }

    private static Summary Summarize(long[] buckets, long sumUs, long maxUs)
    {
        long count = 0;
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
            var rank = Math.Clamp((long)Math.Ceiling(p * count), 1, count);
            long seen = 0;
            for (var index = 0; index < buckets.Length; index++)
            {
                seen += buckets[index];
                if (seen >= rank)
                {
                    return Math.Min(UpperBoundOf(index), maxUs) / 1000.0;
                }
            }

            return maxUs / 1000.0;
        }

        return new Summary(count, (double)sumUs / count / 1000.0, PercentileMs(0.50), PercentileMs(0.99), maxUs / 1000.0);
    }

    /// <summary>정렬된 표본의 p 백분위(0 &lt; p ≤ 1, 가장 가까운 순위, 보간 없음). 히스토그램 값과 견줄 정확한 기준값(테스트).</summary>
    public static double Percentile(IReadOnlyList<double> sorted, double p)
    {
        if (sorted.Count == 0)
        {
            return 0;
        }

        var rank = (int)Math.Ceiling(p * sorted.Count);
        return sorted[Math.Clamp(rank, 1, sorted.Count) - 1];
    }
}

/// <summary>
/// 채팅 본문에 실어 보내는 보낸 시각. 봇은 모두 한 프로세스라 <see cref="System.Diagnostics.Stopwatch"/> 시계가 같다 --
/// 받는 봇이 지금 시각에서 빼면 보낸 쪽 → 서버 → 받는 쪽 지연이 된다. 프로토콜은 바꾸지 않는다(채팅 문자열 그대로).
/// </summary>
public static class LatencyStamp
{
    private const string Prefix = "t:";

    public static string Make(long timestamp) => Prefix + timestamp.ToString(System.Globalization.CultureInfo.InvariantCulture);

    /// <summary>시각을 실은 채팅이면 true. 다른 채팅(사람, wander 모드 문구)은 false.</summary>
    public static bool TryRead(string text, out long timestamp)
    {
        timestamp = 0;
        return text.StartsWith(Prefix, StringComparison.Ordinal)
               && long.TryParse(text.AsSpan(Prefix.Length), System.Globalization.NumberStyles.None,
                                System.Globalization.CultureInfo.InvariantCulture, out timestamp);
    }

    /// <summary>보낸 시각에서 지금까지(ms).</summary>
    public static double ElapsedMs(long sentTimestamp, long nowTimestamp) =>
        (nowTimestamp - sentTimestamp) * 1000.0 / System.Diagnostics.Stopwatch.Frequency;
}

/// <summary>
/// 응답을 기다리는 요청 하나의 보낸 시각(부하 봇 handoff: 경계를 넘는 이동 → 새 존 입장 통지). 응답이 오지 않은 요청이 남아
/// 다음 응답의 지연을 부풀리지 않게, 새 요청이 오거나 시한이 지나면 앞 요청을 버리고 "응답 없음"으로 센다(12-07 리뷰 C1-10).
/// 응답은 요청과 짝이 맞을 때만 센다: 요청의 표(handoff = 들어갈 존 id)가 같고, 요청을 보낸 뒤에 받은 것이어야 한다 -- 덮어쓴 앞 요청의
/// 늦은 응답이 새 요청의 지연(짧게, 최악 음수 → 0)으로 잡히지 않게(12-07 4차 리뷰 C1-03). 짝이 아닌 응답은 버리고 계속 기다린다.
/// 시각은 <see cref="System.Diagnostics.Stopwatch"/> 틱. 한 스레드(봇 하나의 Task)만 쓴다.
/// </summary>
public sealed class PendingLatency(long timeoutTicks)
{
    private long sentAt_;   // 0 = 기다리는 것 없음
    private long tag_;      // 기다리는 요청의 표(handoff = 들어갈 존 id)

    /// <summary>응답 없이 버린 요청 수(새 요청이 앞 요청을 덮었거나 시한을 넘김).</summary>
    public long Lost { get; private set; }

    public bool Pending => sentAt_ != 0;

    /// <summary>요청을 보냈다. 앞 요청이 아직 남아 있으면 응답 없음으로 세고 새 시각·표로 바꾼다.</summary>
    public void Start(long now, long tag = 0)
    {
        if (sentAt_ != 0)
        {
            ++Lost;
        }

        sentAt_ = now == 0 ? 1 : now;
        tag_ = tag;
    }

    /// <summary>응답이 왔다. 기다리던 요청과 짝이 맞으면(같은 표, 보낸 뒤에 받음) 그 지연(ms)을 돌려주고 비운다. 아니면 null 이고 계속 기다린다.</summary>
    public double? Complete(long receivedAt, long tag = 0)
    {
        if (sentAt_ == 0 || tag != tag_ || receivedAt < sentAt_)
        {
            return null;
        }

        var elapsed = LatencyStamp.ElapsedMs(sentAt_, receivedAt);
        sentAt_ = 0;
        return elapsed;
    }

    /// <summary>시한을 넘긴 요청이 있으면 버리고 응답 없음으로 센다. 버렸으면 true.</summary>
    public bool Expire(long now)
    {
        if (sentAt_ == 0 || now - sentAt_ < timeoutTicks)
        {
            return false;
        }

        sentAt_ = 0;
        ++Lost;
        return true;
    }
}
