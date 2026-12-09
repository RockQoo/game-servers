using StressBot;

namespace ClientTests;

// 봇 접속 루프(RampSchedule.RunAsync, Program.cs 가 부르는 그 함수)를 가짜 시계로 돌린다. Task.Delay 는 Windows 타이머 해상도(15.625ms) 칸 끝에서 깬다.
[TestClass]
public sealed class RampScheduleTests
{
    private static readonly TimeSpan TimerTick = TimeSpan.FromTicks(156_250);

    private static TimeSpan WakeOnTimerTick(TimeSpan due) =>
        TimeSpan.FromTicks((due.Ticks + TimerTick.Ticks - 1) / TimerTick.Ticks * TimerTick.Ticks);

    // 기다리기는 시계를 wake(지금, 깨울 시각)로 옮기고 바로 끝난다(실제로 기다리지 않음). 봇마다 띄운 시각을 돌려준다.
    private static List<TimeSpan> Launch(double perSecond, int bots, Func<TimeSpan, TimeSpan, TimeSpan> wake)
    {
        var launched = new List<TimeSpan>();
        var now = TimeSpan.Zero;
        var run = RampSchedule.RunAsync(Enumerable.Range(0, bots), perSecond, () => now,
                                        (interval, _) =>
                                        {
                                            now = wake(now, now + interval);
                                            return Task.CompletedTask;
                                        },
                                        _ => launched.Add(now), CancellationToken.None);
        Assert.IsTrue(run.IsCompleted);
        run.GetAwaiter().GetResult();
        return launched;
    }

    [TestMethod]
    public void SecondBotIsDueOneIntervalAfterFirst()
    {
        Assert.AreEqual(TimeSpan.FromMilliseconds(20), RampSchedule.NextDue(TimeSpan.Zero, 50, TimeSpan.Zero));
    }

    [TestMethod]
    public void FirstBotLaunchesAtOnceThenOnePerInterval()
    {
        var launched = Launch(50, 4, (_, due) => due);
        CollectionAssert.AreEqual(new[] { 0, 20, 40, 60 }.Select(ms => TimeSpan.FromMilliseconds(ms)).ToList(), launched);
    }

    [TestMethod]
    public void LateTimerWakeIsTakenOutOfTheNextWait()
    {
        // 20ms 에 깨워야 할 것을 31ms 에 깨웠다: 다음 봇은 40ms 예정이라 9ms 만 기다린다.
        Assert.AreEqual(TimeSpan.FromMilliseconds(40), RampSchedule.NextDue(TimeSpan.FromMilliseconds(20), 50, TimeSpan.FromMilliseconds(31)));
    }

    [TestMethod]
    public void TimerResolutionDoesNotSlowTheAverageRate()
    {
        // 간격마다 Delay(20ms) 하던 때는 32ms 마다 깨어 초당 약 32명이었다.
        var launched = Launch(50, 600, (_, due) => WakeOnTimerTick(due));
        var inTenSeconds = launched.Count(at => at < TimeSpan.FromSeconds(10));
        Assert.IsTrue(inTenSeconds is >= 499 and <= 501, $"10초에 {inTenSeconds}명");
    }

    [TestMethod]
    public void StalledLoopLaunchesOnlyABoundedBurstWhenItWakes()
    {
        // 1초째에 루프가 5초 멈췄다(스레드 풀 밀림·GC·디버거). 깨어난 순간 밀린 봇 250명을 한꺼번에 띄우면 로그인이 몰린다.
        var stalled = false;
        var launched = Launch(50, 600, (now, due) =>
        {
            if (!stalled && due > TimeSpan.FromSeconds(1))
            {
                stalled = true;
                return TimeSpan.FromSeconds(6);
            }

            return WakeOnTimerTick(due);
        });

        var burst = launched.Count(at => at == TimeSpan.FromSeconds(6));
        // 깨어난 봇(제 차례였다) + MaxLag 만큼 뒤처진 봇들 + 예정 시각이 바로 지금인 봇.
        var limit = (int)Math.Ceiling(RampSchedule.MaxLag.TotalSeconds * 50) + 2;
        Assert.IsTrue(burst <= limit, $"깨어난 순간 {burst}명(상한 {limit})");

        // 그 뒤로는 다시 초당 50명이다.
        var nextSecond = launched.Count(at => at > TimeSpan.FromSeconds(6) && at <= TimeSpan.FromSeconds(7));
        Assert.IsTrue(nextSecond is >= 49 and <= 51, $"깨어난 뒤 1초에 {nextSecond}명");
    }

    [TestMethod]
    public void StallDelaysTheEndOnlyByTheTimeOverMaxLag()
    {
        // 5초 멈춤 중 MaxLag(100ms) 몫은 따라잡으므로 마지막 봇은 약 4.9초만 늦다(demo.ps1 준비 시한 주석).
        var normal = Launch(50, 600, (_, due) => WakeOnTimerTick(due));
        var stalled = false;
        var late = Launch(50, 600, (now, due) =>
        {
            if (!stalled && due > TimeSpan.FromSeconds(1))
            {
                stalled = true;
                return due + TimeSpan.FromSeconds(5);
            }

            return WakeOnTimerTick(due);
        });

        var lost = late[^1] - normal[^1];
        var expected = TimeSpan.FromSeconds(5) - RampSchedule.MaxLag;
        Assert.IsTrue((lost - expected).Duration() <= TimeSpan.FromMilliseconds(20), $"늦어진 시간 {lost.TotalMilliseconds}ms");
    }

    [TestMethod]
    public void CancelStopsTheWaitBetweenBots()
    {
        // 실제 Task.Delay 다. 가장 느린 --ramp(간격 100초)에서 첫 봇 뒤 Ctrl+C 가 남은 간격을 다 기다리지 않게.
        using var stop = new CancellationTokenSource();
        var launched = 0;
        var clock = System.Diagnostics.Stopwatch.StartNew();
        var run = RampSchedule.RunAsync(Enumerable.Range(0, 3), RampSchedule.MinRate, () => clock.Elapsed,
                                        Task.Delay, _ => ++launched, stop.Token);
        stop.CancelAfter(TimeSpan.FromMilliseconds(100));
        Assert.IsTrue(run.Wait(TimeSpan.FromSeconds(5)), "취소 뒤 5초 안에 끝나지 않았다");
        Assert.AreEqual(1, launched);
    }

    // 봇을 띄울 때마다 시계가 1초 뛴다: 예정 시각이 늘 지나 있어(따라잡는 중) 기다리기를 부르지 않는다. 그때 멈추는 것은 맨 위 토큰 검사뿐이다.
    private static (int Launched, int Delays) LaunchWhileCatchingUp(int bots, CancellationTokenSource stop, int cancelAfter)
    {
        var now = TimeSpan.Zero;
        var launched = 0;
        var delays = 0;
        var run = RampSchedule.RunAsync(Enumerable.Range(0, bots), 50, () => now,
                                        (_, _) =>
                                        {
                                            ++delays;
                                            return Task.CompletedTask;
                                        },
                                        _ =>
                                        {
                                            now += TimeSpan.FromSeconds(1);
                                            if (++launched == cancelAfter)
                                            {
                                                stop.Cancel();
                                            }
                                        },
                                        stop.Token);
        Assert.IsTrue(run.IsCompleted);
        run.GetAwaiter().GetResult();
        return (launched, delays);
    }

    [TestMethod]
    public void CancelWhileCatchingUpStopsBeforeTheNextBot()
    {
        using var stop = new CancellationTokenSource();
        var (launched, delays) = LaunchWhileCatchingUp(10, stop, cancelAfter: 3);
        Assert.AreEqual(0, delays);
        Assert.AreEqual(3, launched);
    }

    [TestMethod]
    public void AlreadyCanceledTokenLaunchesNoBot()
    {
        using var stop = new CancellationTokenSource();
        stop.Cancel();
        var (launched, _) = LaunchWhileCatchingUp(10, stop, cancelAfter: 0);
        Assert.AreEqual(0, launched);
    }

    [TestMethod]
    public void CancelFromAnotherSourceIsNotSwallowed()
    {
        // 기다리기가 우리 토큰과 무관하게 취소되면(다른 토큰·시간 초과) 접속 루프가 조용히 끝나 남은 봇을 안 띄운 흔적이 없었다.
        var launched = 0;
        var run = RampSchedule.RunAsync(Enumerable.Range(0, 3), 50, () => TimeSpan.Zero,
                                        (_, _) => Task.FromCanceled(new CancellationToken(true)), _ => ++launched, CancellationToken.None);
        Assert.IsTrue(run.IsCompleted);
        Assert.Throws<OperationCanceledException>(() => run.GetAwaiter().GetResult());
        Assert.AreEqual(1, launched);
    }

    [TestMethod]
    [DataRow("50", 50.0)]
    [DataRow("0.5", 0.5)]
    public void ParseRateAcceptsPositiveFinite(string text, double expected)
    {
        Assert.AreEqual(expected, RampSchedule.ParseRate(text));
    }

    [TestMethod]
    [DataRow("-50")]       // 전에는 예정 시각이 늘 지나 있어 전원이 한꺼번에 붙었다
    [DataRow("0")]         // 1/0 = ∞ 라 첫 봇 뒤 OverflowException
    [DataRow("-0")]
    [DataRow("NaN")]
    [DataRow("Infinity")]
    [DataRow("1e400")]     // 범위를 넘으면 ∞ 로 읽힌다
    [DataRow("abc")]       // 전에는 --ramp 없는 FormatException
    [DataRow("")]
    [DataRow("0,5")]       // 전에는 천 단위 쉼표로 읽혀 5(열 배 빠른 접속)
    [DataRow("1e-300")]    // 전에는 받았고 첫 봇 뒤 NextDue 가 OverflowException(간격 1e300초)
    [DataRow("1e-8")]      // 전에는 받았고 다음 봇까지 약 3년
    [DataRow("0.009")]
    [DataRow("1e300")]     // 전에는 받았고 간격이 0틱이라 전원 한꺼번에
    [DataRow("10001")]
    public void ParseRateRejectsOutOfRangeAndNonNumber(string text)
    {
        var error = Assert.ThrowsExactly<ArgumentException>(() => RampSchedule.ParseRate(text));
        StringAssert.Contains(error.Message, "--ramp");
    }

    [TestMethod]
    [DataRow("0.01", 100L * TimeSpan.TicksPerSecond)]   // 간격 100초
    [DataRow("10000", 1000L)]                           // 간격 0.1ms = 1000틱
    public void ParseRateBoundsKeepNextDueInRange(string text, long expectedTicks)
    {
        var perSecond = RampSchedule.ParseRate(text);
        var due = RampSchedule.NextDue(TimeSpan.Zero, perSecond, TimeSpan.Zero);
        Assert.AreEqual(TimeSpan.FromTicks(expectedTicks), due);
    }

    [TestMethod]
    public void NextDueRejectsRateThatSkipsParse()
    {
        Assert.ThrowsExactly<ArgumentOutOfRangeException>(() => RampSchedule.NextDue(TimeSpan.Zero, -50, TimeSpan.Zero));
    }
}
