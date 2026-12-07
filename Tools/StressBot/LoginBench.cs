using System.Diagnostics;
using GameClient.Net;

namespace StressBot;

/// <summary>
/// --mode=login: 이미 있는 계정의 로그인 처리량. 두 단계다.
///   1. 준비: 계정 --bots 개(이름 = 접두사 + 번호)로 한 번씩 로그인해 계정을 만들어 둔다(새 계정 만들기는 재지 않는다).
///   2. 측정(--duration 초): 동시 --login-concurrency 개(기본 4)가 계정을 차례로 돌며 접속 → C2WLogin → 성공 응답 → 연결 닫기(RST, TIME_WAIT 로 임시 포트가 바닥나지 않게)를 되풀이한다.
/// 주기마다 초당 로그인 수와 로그인 시간(첫 C2WLogin 을 보낸 때부터 성공 응답까지, 306 다시 보내기 대기 포함) P50/P99 를 찍는다.
/// 같은 계정이 앞 접속의 퇴장을 마치기 전에 다시 오면 서버가 306 으로 답한다 -- 봇과 같은 LoginRetry 로 다시 보내고 retries 로 센다.
/// </summary>
public static class LoginBench
{
    private const double PrepareTimeoutSeconds = 30;

    public static async Task<int> RunAsync(Options options)
    {
        var colon = options.Server.LastIndexOf(':');
        var host = options.Server[..colon];
        var port = int.Parse(options.Server[(colon + 1)..]);
        var names = Enumerable.Range(0, options.Bots).Select(index => $"{options.Prefix}{index}").ToArray();

        // 1. 준비 -- 계정을 만든다. 같은 동시 수로 하면 오래 걸리므로 넉넉히(20) 돈다.
        var prepareClock = Stopwatch.StartNew();
        var prepared = 0;
        var prepareNext = -1;
        await Task.WhenAll(Enumerable.Range(0, Math.Min(20, names.Length)).Select(_ => Task.Run(async () =>
        {
            int index;
            while ((index = Interlocked.Increment(ref prepareNext)) < names.Length)
            {
                if (await LoginOnceAsync(host, port, names[index], options, ClassOf(index)).ConfigureAwait(false) is not null)
                {
                    Interlocked.Increment(ref prepared);
                }
            }
        }))).ConfigureAwait(false);
        Console.WriteLine($"[stress] login 준비: 계정 {prepared}/{names.Length}개 {prepareClock.Elapsed.TotalSeconds:F1}초");
        if (prepared < names.Length)
        {
            Console.WriteLine($"[stress] 실패: 준비 로그인 {prepared}/{names.Length}, 끊김 이유: {string.Join(", ", Stats.CloseReasons.Select(p => $"{p.Key}:{p.Value}"))}");
            return 1;
        }

        // 2. 측정. 시작·끝 시각 줄로 측정 구간을 표시한다(준비 몫을 Scripts/perf.ps1 이 잘라 내게, 12-07 4차 리뷰 C1-02).
        if (options.WarmupSeconds > 0)
        {
            await Task.Delay(TimeSpan.FromSeconds(options.WarmupSeconds)).ConfigureAwait(false);
        }

        Stats.MarkMeasureStart();
        using var stop = new CancellationTokenSource(TimeSpan.FromSeconds(options.Duration));
        stop.Token.Register(Stats.MarkMeasureEnd);
        Console.CancelKeyPress += (_, e) =>
        {
            e.Cancel = true;
            stop.Cancel();
        };

        var latency = new LatencyStats();
        var clock = Stopwatch.StartNew();
        var next = -1;
        long logins = 0;
        long failures = 0;
        var report = Task.Run(async () =>
        {
            long last = 0;
            var lastAt = 0.0;
            try
            {
                while (!stop.IsCancellationRequested)
                {
                    await Task.Delay(TimeSpan.FromSeconds(options.ReportSeconds), stop.Token).ConfigureAwait(false);
                    var now = clock.Elapsed.TotalSeconds;
                    var total = Interlocked.Read(ref logins);
                    Console.WriteLine($"[stress] {now,4:F0}s login logins={total} loginsPerSec={(total - last) / (now - lastAt):F1} " +
                                      $"failed={Interlocked.Read(ref failures)} retries={Stats.LoginRetries} loginMs {latency.Take()}");
                    (last, lastAt) = (total, now);
                }
            }
            catch (OperationCanceledException)
            {
            }
        });

        await Task.WhenAll(Enumerable.Range(0, options.LoginConcurrency).Select(_ => Task.Run(async () =>
        {
            while (!stop.IsCancellationRequested)
            {
                var index = (int)((uint)Interlocked.Increment(ref next) % (uint)names.Length);
                if (await LoginOnceAsync(host, port, names[index], options, ClassOf(index)).ConfigureAwait(false) is { } ms)
                {
                    latency.Add(ms);
                    Interlocked.Increment(ref logins);
                }
                else if (!stop.IsCancellationRequested)
                {
                    Interlocked.Increment(ref failures);
                }
            }
        }))).ConfigureAwait(false);
        await report.ConfigureAwait(false);

        var seconds = clock.Elapsed.TotalSeconds;
        Console.WriteLine();
        Console.WriteLine($"[stress] login 끝 {seconds:F0}초 -- 동시 {options.LoginConcurrency}, 계정 {names.Length}개, logins={logins} loginsPerSec={logins / seconds:F1} " +
                          $"failed={failures} retries={Stats.LoginRetries} loginMs {latency.Total()}");
        Console.WriteLine($"[stress] 끊김 이유: {(Stats.CloseReasons.IsEmpty ? "-" : string.Join(", ", Stats.CloseReasons.Select(p => $"{p.Key}:{p.Value}")))}");
        Console.WriteLine(failures > 0 ? $"[stress] 실패: 로그인 실패 {failures}" : "[stress] 통과");
        return failures > 0 ? 1 : 0;
    }

    private static CharacterClass ClassOf(int index) => Bot.Classes[index % Bot.Classes.Count].Id;

    /// <summary>접속 → 로그인 → 성공이면 걸린 시간(ms), 아니면 null. 끝나면 RST 로 닫는다.</summary>
    private static async Task<double?> LoginOnceAsync(string host, int port, string name, Options options, CharacterClass classId)
    {
        var link = new GameLink();
        try
        {
            return await LoginOnceCoreAsync(link, host, port, name, options, classId).ConfigureAwait(false);
        }
        finally
        {
            link.Abort();   // TIME_WAIT 를 남기지 않는다(GameLink.Abort 주석)
        }
    }

    private static async Task<double?> LoginOnceCoreAsync(GameLink link, string host, int port, string name, Options options, CharacterClass classId)
    {
        var error = await link.ConnectAsync(host, port, TimeSpan.FromSeconds(10)).ConfigureAwait(false);
        if (error is not null)
        {
            Stats.Count(Stats.CloseReasons, "connect: " + error);
            return null;
        }

        var clock = Stopwatch.StartNew();
        var sentAt = Stopwatch.GetTimestamp();
        var retry = new LoginRetry();
        link.Send(PacketId.C2WLogin, Packets.Login(name, options.Password, classId));
        while (clock.Elapsed.TotalSeconds < PrepareTimeoutSeconds)
        {
            if (link.ClosedReason is { } reason)
            {
                Stats.Count(Stats.CloseReasons, reason);
                return null;
            }

            while (link.TryDequeue(out var packet))
            {
                if (packet.Id != PacketId.W2CLogin)
                {
                    continue;
                }

                if (Packets.TryReadLoginResult(packet.Body, out var loginError, out _, out _, out _, out _) && loginError == 0)
                {
                    return LatencyStamp.ElapsedMs(sentAt, packet.ReceivedAt);   // 받은 시각은 수신 Task 가 찍은 것
                }

                if (!retry.OnRefused(loginError, clock.Elapsed.TotalSeconds))
                {
                    Stats.Count(Stats.CloseReasons, $"login error {loginError}");
                    return null;
                }
            }

            if (retry.Due(clock.Elapsed.TotalSeconds))
            {
                link.Send(PacketId.C2WLogin, Packets.Login(name, options.Password, classId));
                Interlocked.Increment(ref Stats.LoginRetries);
            }

            // 받으면 바로 깬다(Task.Delay 주기 약 15ms 를 처리량에 섞지 않게). 0.1초마다는 306 다시 보내기 때를 본다.
            // 측정이 끝나도 지금 로그인은 끝까지 기다린다.
            await link.WaitForPacketAsync(TimeSpan.FromMilliseconds(100)).ConfigureAwait(false);
        }

        Stats.Count(Stats.CloseReasons, "login timeout");
        return null;
    }
}
