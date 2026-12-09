using System.Globalization;

namespace StressBot;

/// <summary>
/// 봇 접속 일정(--ramp, 초당 접속 수). 한꺼번에 붙으면 로그인(DB)이 몰린다. 재현: ClientTests RampScheduleTests.
/// </summary>
public static class RampSchedule
{
    public static double ParseRate(string text) => double.Parse(text, CultureInfo.InvariantCulture);

    // previousDue: 방금 띄운 봇의 예정 시각(첫 봇은 0). 돌려준 값이 다음 봇의 예정 시각이고, now 가 그보다 앞이면 그만큼 기다린다.
    public static TimeSpan NextDue(TimeSpan previousDue, double perSecond, TimeSpan now) =>
        previousDue + TimeSpan.FromSeconds(1 / perSecond);
}
