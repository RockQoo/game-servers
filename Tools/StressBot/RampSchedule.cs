using System.Globalization;

namespace StressBot;

/// <summary>
/// 봇 접속 일정(--ramp, 초당 접속 수). 한꺼번에 붙으면 로그인(DB)이 몰린다. 재현: ClientTests RampScheduleTests.
/// </summary>
public static class RampSchedule
{
    // 예정보다 이만큼까지만 뒤처진 것으로 본다(토큰 버킷의 버스트 상한). 타이머 해상도(15.6ms) 몇 칸은 따라잡아 평균 속도를 맞추고,
    // 루프가 오래 멈췄으면(스레드 풀 밀림·GC·디버거) 밀린 봇을 한꺼번에 띄우지 않고 깨어난 봇과 MaxLag × 초당 수 + 1명(--ramp=50 이면 7명)만 띄운 뒤 다시 간격대로 간다.
    public static readonly TimeSpan MaxLag = TimeSpan.FromMilliseconds(100);

    public static double ParseRate(string text) => double.Parse(text, CultureInfo.InvariantCulture);

    // previousDue: 방금 띄운 봇의 예정 시각(첫 봇은 0). 돌려준 값이 다음 봇의 예정 시각이고, now 가 그보다 앞이면 그만큼 기다린다.
    public static TimeSpan NextDue(TimeSpan previousDue, double perSecond, TimeSpan now)
    {
        var due = previousDue + TimeSpan.FromSeconds(1 / perSecond);
        var earliest = now - MaxLag;
        return due < earliest ? earliest : due;
    }
}
