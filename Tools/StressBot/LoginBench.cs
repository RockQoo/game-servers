using System.Diagnostics;
using GameClient.Net;

namespace StressBot;

/// <summary>
/// --mode=login: 이미 있는 계정의 로그인 처리량(새 계정 만들기는 준비 단계라 재지 않는다).
/// loginMs 는 첫 C2WLogin 부터 성공 응답까지라 306 다시 보내기 대기가 들어 있다.
/// </summary>
public static class LoginBench
{
    private const double PrepareTimeoutSeconds = 30;
    // 준비(계정 만들기) 동시 수
    private const Int32 PrepareWorkers = 20;
    // 다시 보내기·측정 끝을 보려고 응답을 이만큼씩 나눠 기다린다
    private const Int32 LoginWaitSliceMs = 100;

    public static async Task<Int32> RunAsync(Options options)
    {
        var colon = options.Server.LastIndexOf(':');
        var host = options.Server[..colon];
        var port = Int32.Parse(options.Server[(colon + 1)..]);
        var names = Enumerable.Range(0, options.Bots).Select(index => $"{options.Prefix}{index}").ToArray();

        var prepared = await PrepareAccountsAsync(host, port, names, options).ConfigureAwait(false);
        if (prepared < names.Length)
        {
            Console.WriteLine(
                $"[stress] 실패: 준비 로그인 {prepared}/{names.Length}, 끊김 이유: " +
                $"{string.Join(", ", Stats.CloseReasons.Select(p => $"{p.Key}:{p.Value}"))}");
            return 1;
        }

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
        Int64 logins = 0;
        Int64 failures = 0;
        var report = Task.Run(async () =>
        {
            Int64 last = 0;
            var lastAt = 0.0;
            try
            {
                while (!stop.IsCancellationRequested)
                {
                    await Task.Delay(TimeSpan.FromSeconds(options.ReportSeconds), stop.Token).ConfigureAwait(false);
                    var now = clock.Elapsed.TotalSeconds;
                    var total = Interlocked.Read(ref logins);
                    Console.WriteLine(
                        $"[stress] {now,Stats.SecondsColumnWidth:F0}s login logins={total} " +
                        $"loginsPerSec={(total - last) / (now - lastAt):F1} " +
                        $"failed={Interlocked.Read(ref failures)} retries={Stats.LoginRetries} loginMs " +
                        $"{latency.Take()}");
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
                var index = (Int32)((UInt32)Interlocked.Increment(ref next) % (UInt32)names.Length);
                if (await LoginOnceAsync(host, port, names[index], options, ClassOf(index))
                    .ConfigureAwait(false) is { } ms)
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
        Console.WriteLine(
            $"[stress] login 끝 {seconds:F0}초 -- 동시 {options.LoginConcurrency}, 계정 {names.Length}개, logins={logins} " +
            $"loginsPerSec={logins / seconds:F1} " +
            $"failed={failures} retries={Stats.LoginRetries} loginMs {latency.Total()}");
        var closeReasons = string.Join(", ", Stats.CloseReasons.Select(p => $"{p.Key}:{p.Value}"));
        Console.WriteLine($"[stress] 끊김 이유: {(Stats.CloseReasons.IsEmpty ? "-" : closeReasons)}");
        Console.WriteLine(failures > 0 ? $"[stress] 실패: 로그인 실패 {failures}" : "[stress] 통과");
        return failures > 0 ? 1 : 0;
    }

    // 준비(계정 만들기)는 측정 동시 수로 하면 오래 걸려 20 으로 돈다. 로그인에 성공한 계정 수를 돌려준다.
    private static async Task<Int32> PrepareAccountsAsync(string host, Int32 port, string[] names, Options options)
    {
        var prepareClock = Stopwatch.StartNew();
        var prepared = 0;
        var prepareNext = -1;
        await Task.WhenAll(Enumerable.Range(0, Math.Min(PrepareWorkers, names.Length)).Select(_ => Task.Run(async () =>
        {
            Int32 index;
            while ((index = Interlocked.Increment(ref prepareNext)) < names.Length)
            {
                if (await LoginOnceAsync(host, port, names[index], options, ClassOf(index))
                    .ConfigureAwait(false) is not null)
                {
                    Interlocked.Increment(ref prepared);
                }
            }
        }))).ConfigureAwait(false);
        Console.WriteLine($"[stress] login 준비: 계정 {prepared}/{names.Length}개 {prepareClock.Elapsed.TotalSeconds:F1}초");
        return prepared;
    }

    private static CharacterClass ClassOf(Int32 index) => Bot.Classes[index % Bot.Classes.Count].Id;

    /// <summary>성공이면 걸린 시간(ms), 아니면 null.</summary>
    private static async Task<double?> LoginOnceAsync(string host, Int32 port, string name, Options options,
        CharacterClass classId)
    {
        var link = new GameLink();
        try
        {
            return await LoginOnceCoreAsync(link, host, port, name, options, classId).ConfigureAwait(false);
        }
        finally
        {
            // RST: 접속·닫기를 초당 수백 번 하면 TIME_WAIT 로 임시 포트가 바닥난다
            link.Abort();
        }
    }

    private static async Task<double?> LoginOnceCoreAsync(GameLink link, string host, Int32 port, string name,
        Options options, CharacterClass classId)
    {
        var error = await link.ConnectAsync(host, port, TimeSpan.FromSeconds(Bot.ConnectTimeoutSeconds))
            .ConfigureAwait(false);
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

                if (Packets.TryReadLoginResult(packet.BodyBytes, out var loginError, out _, out _, out _, out _)
                    && loginError == 0)
                {
                    return LatencyStamp.ElapsedMs(sentAt, packet.ReceivedAt);
                }

                if (!retry.TryScheduleRetry(loginError, clock.Elapsed.TotalSeconds))
                {
                    Stats.Count(Stats.CloseReasons, $"login error {loginError}");
                    return null;
                }
            }

            if (retry.TryTakeResend(clock.Elapsed.TotalSeconds))
            {
                link.Send(PacketId.C2WLogin, Packets.Login(name, options.Password, classId));
                Interlocked.Increment(ref Stats.LoginRetries);
            }

            // Task.Delay 가 아니다: 그 주기(약 15ms)가 처리량에 섞인다. 0.1초 시간 초과는 306 다시 보낼 때를 보려고.
            // 측정이 끝나도 지금 로그인은 끝까지 기다린다.
            await link.WaitForPacketAsync(TimeSpan.FromMilliseconds(LoginWaitSliceMs)).ConfigureAwait(false);
        }

        Stats.Count(Stats.CloseReasons, "login timeout");
        return null;
    }
}
