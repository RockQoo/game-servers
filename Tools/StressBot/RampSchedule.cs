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
            : throw new ArgumentException($"--ramp={text} 은 {MinRate} 이상 {MaxRate} 이하의 수여야 한다(초당 접속 수)");
    }

    // 하한: 간격 100초까지(더 작으면 사실상 멈추고, 1e-300 같은 값은 1/perSecond 가 TimeSpan 을 넘는다).
    // 상한: 간격 0.1ms 까지(1e7 를 넘으면 간격이 0틱이 되어 전원 한꺼번에가 된다).
    public const double MinRate = 0.01;
    public const double MaxRate = 10_000;

    public static bool IsValidRate(double perSecond) => perSecond is >= MinRate and <= MaxRate;

    // previousDue: 방금 띄운 봇의 예정 시각(첫 봇은 0). 돌려준 값이 다음 봇의 예정 시각이고, now 가 그보다 앞이면 그만큼 기다린다.
    public static TimeSpan NextDue(TimeSpan previousDue, double perSecond, TimeSpan now)
    {
        if (!IsValidRate(perSecond))
        {
            throw new ArgumentOutOfRangeException(nameof(perSecond), perSecond, $"{MinRate} 이상 {MaxRate} 이하여야 한다");
        }

        var due = previousDue + TimeSpan.FromSeconds(1 / perSecond);
        var earliest = now - MaxLag;
        return due < earliest ? earliest : due;
    }

    // 봇 접속 루프(Program.cs 와 테스트가 같이 부른다, 시계·기다리기는 바꿔 끼운다).
    // 간격마다 Delay 하면 Windows 타이머 해상도(약 15.6ms)로 깨어나 --ramp=50 이 초당 약 32명이 된다.
    // 그래서 예정 시각까지 남은 시간만 기다리고, 늦었으면 바로 띄워 평균 속도를 맞춘다(NextDue).
    public static async Task RunAsync<T>(IEnumerable<T> items, double perSecond, Func<TimeSpan> clock,
                                         Func<TimeSpan, CancellationToken, Task> delay, Action<T> launch, CancellationToken token)
    {
        var due = TimeSpan.Zero;
        foreach (var item in items)
        {
            if (token.IsCancellationRequested)
            {
                break;
            }

            launch(item);
            var now = clock();
            due = NextDue(due, perSecond, now);
            if (due > now)
            {
                try
                {
                    await delay(due - now, token).ConfigureAwait(false);
                }
                // 우리 토큰 취소만 정상 종료다. 다른 이유의 취소를 삼키면 남은 봇을 안 띄운 흔적이 없다(재현: CancelFromAnotherSourceIsNotSwallowed).
                catch (OperationCanceledException) when (token.IsCancellationRequested)
                {
                    break;
                }
            }
        }
    }
}
