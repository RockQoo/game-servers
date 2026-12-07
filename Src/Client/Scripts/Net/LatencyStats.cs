namespace GameClient.Net;

/// <summary>
/// 지연 표본(ms)을 모았다가 구간마다 P50·P99·최대를 낸다. 부하 봇 측정 모드(받는 쪽 채팅 지연, 존 이동 지연, 로그인 시간)가 쓴다.
/// 여러 Task 가 같이 더하므로 잠금 하나로 지킨다(표본은 초당 수천 개 수준이라 잠금 비용은 문제가 아니다).
/// 백분위는 가장 가까운 순위(nearest-rank): 정렬한 n 개 중 ceil(p x n) 번째 값 -- 보간하지 않아 실제로 잰 값만 나온다.
/// </summary>
public sealed class LatencyStats
{
    public readonly record struct Summary(long Count, double AvgMs, double P50Ms, double P99Ms, double MaxMs)
    {
        public static readonly Summary Empty = new(0, 0, 0, 0, 0);

        public override string ToString() => $"n={Count} avg={AvgMs:F1} p50={P50Ms:F1} p99={P99Ms:F1} max={MaxMs:F1}";
    }

    private readonly object lock_ = new();
    private List<double> window_ = [];   // 지난 Take 이후
    private readonly List<double> all_ = [];   // 실행 전체(끝 요약용)

    public void Add(double ms)
    {
        lock (lock_)
        {
            window_.Add(ms);
            all_.Add(ms);
        }
    }

    /// <summary>지난 호출 이후 구간의 요약. 읽으면 구간을 비운다(전체 요약은 남는다).</summary>
    public Summary Take()
    {
        List<double> taken;
        lock (lock_)
        {
            taken = window_;
            window_ = [];
        }

        return Summarize(taken);
    }

    /// <summary>실행 전체 요약.</summary>
    public Summary Total()
    {
        List<double> copy;
        lock (lock_)
        {
            copy = [.. all_];
        }

        return Summarize(copy);
    }

    public static Summary Summarize(List<double> samples)
    {
        if (samples.Count == 0)
        {
            return Summary.Empty;
        }

        samples.Sort();
        return new Summary(samples.Count, samples.Average(), Percentile(samples, 0.50), Percentile(samples, 0.99), samples[^1]);
    }

    /// <summary>정렬된 표본의 p 백분위(0 &lt; p ≤ 1, 가장 가까운 순위).</summary>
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
