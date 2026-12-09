using StressBot;

namespace ClientTests;

// 봇 접속 루프(Tools/StressBot/Program.cs)를 시계를 흉내 내 돌린다. Task.Delay 는 Windows 타이머 해상도(15.625ms) 칸 끝에서 깬다.
[TestClass]
public sealed class RampScheduleTests
{
    private static readonly TimeSpan TimerTick = TimeSpan.FromTicks(156_250);

    private static TimeSpan WakeOnTimerTick(TimeSpan due) =>
        TimeSpan.FromTicks((due.Ticks + TimerTick.Ticks - 1) / TimerTick.Ticks * TimerTick.Ticks);

    // Program.cs 접속 루프와 같은 순서: 띄우고 → 다음 예정 시각 → 남았으면 기다린다. 봇마다 띄운 시각을 돌려준다.
    private static List<TimeSpan> Launch(double perSecond, int bots, Func<TimeSpan, TimeSpan, TimeSpan> wake)
    {
        var launched = new List<TimeSpan>();
        var now = TimeSpan.Zero;
        var due = TimeSpan.Zero;
        for (var index = 0; index < bots; ++index)
        {
            launched.Add(now);
            due = RampSchedule.NextDue(due, perSecond, now);
            if (due > now)
            {
                now = wake(now, due);
            }
        }

        return launched;
    }

    [TestMethod]
    public void FirstBotWaitsOneInterval()
    {
        Assert.AreEqual(TimeSpan.FromMilliseconds(20), RampSchedule.NextDue(TimeSpan.Zero, 50, TimeSpan.Zero));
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
}
