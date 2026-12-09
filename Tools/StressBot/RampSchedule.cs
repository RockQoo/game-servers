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

    // 0 이하면 예정 시각이 늘 지나 있어 잘못된 인자가 "전원 한꺼번에"(최대 부하)로 바뀌므로 거절한다.
    // NumberStyles.Float: 기본값(AllowThousands)이면 "0,5" 가 오류 없이 5 로 읽힌다.
    public static double ParseRate(string text)
    {
        return double.TryParse(text, NumberStyles.Float, CultureInfo.InvariantCulture, out var perSecond) && IsValidRate(perSecond)
            ? perSecond
            : throw new ArgumentException($"--ramp={text} 은 0보다 큰 유한한 수여야 한다(초당 접속 수)");
    }

    public static bool IsValidRate(double perSecond) => double.IsFinite(perSecond) && perSecond > 0;

    // previousDue: 방금 띄운 봇의 예정 시각(첫 봇은 0). 돌려준 값이 다음 봇의 예정 시각이고, now 가 그보다 앞이면 그만큼 기다린다.
    public static TimeSpan NextDue(TimeSpan previousDue, double perSecond, TimeSpan now)
    {
        if (!IsValidRate(perSecond))
        {
            throw new ArgumentOutOfRangeException(nameof(perSecond), perSecond, "0보다 큰 유한한 수여야 한다");
        }

        var due = previousDue + TimeSpan.FromSeconds(1 / perSecond);
        var earliest = now - MaxLag;
        return due < earliest ? earliest : due;
    }
}
