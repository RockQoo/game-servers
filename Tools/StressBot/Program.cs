using System.Diagnostics;
using StressBot;

// 서버 부하 봇.
//
//   dotnet run -c Release --project Tools/StressBot -- --bots=200 --duration=300
//
// 봇 N개가 접속·로그인해 돌아다니며 몬스터를 때리고 룻을 줍는다. 주기마다 한 줄씩 집계를 찍고, 끝나면 요약과
// "DB 와 맞춰 볼 값"(골드 합, 아이템 개수 합)을 찍는다. 계정 이름은 실행마다 새 접두사라 DB 합계를 그대로 비교할 수 있다.
//
// 멈춤(교착 의심): 움직이는 봇이 서버의 이동 확인을 --stall 초 넘게 못 받으면 STALL 로 찍는다. 그때 서버 덤프를 뜬다.
//
// 살아 있다는 알림: 봇은 로비 3초·존 안 5초마다 C2WPing 을 보낸다(Net/PingTimer.cs). 서버는 접속 뒤(로그인 전 포함) 13초 동안 아무 패킷도 없으면 끊는다.
//   --idle=N    앞 번호 봇 N개는 로그인만 하고 아무것도 하지 않는다(ping 만) -- 조용한 봇이 끊기지 않는지 본다
//   --no-ping   ping 을 보내지 않는다. --idle 과 함께 쓰면 조용한 봇이 서버의 무패킷 시간 초과로 끊기는 것을 본다(끊김이 생기므로 "실패"로 끝난다)
//
// 같은 계정: 서버가 306(같은 계정의 앞선 접속이 남음 -- 서버가 그 접속을 끊는다)으로 답하면 0.5초 뒤 같은 연결로 다시 로그인한다(Net/LoginRetry.cs,
// 상한 10번·10초, 집계 loginRetries). 그래서 같은 --prefix 로 두 번 겹쳐 돌리면 뒤 실행이 앞 실행 봇들을 밀어내고 들어간다(앞 실행은 drop 으로 실패).
// 다른 로그인 오류나 상한을 넘으면 그 봇은 연결을 닫는다(끊김 이유 "login error N").
//
// 측정 모드(--mode, 기본 wander = 위 돌아다니기). 결과 모으기는 Scripts/perf.ps1 이 한다.
//   gather   전원이 한 점(--gather=x,y, 기본 첫 존 가운데)에 모여 1초마다 이동, 2초마다 보낸 시각을 실은 채팅 -- 받는 봇이 chatMs(P50/P99)를 잰다
//   handoff  전원이 첫 존과 오른쪽 존의 경계를 --handoff-every 초(기본 5)마다 같이 넘는다 -- handoffMs(경계 넘는 이동 → 새 존 입장 통지)
//   login    계정 --bots 개를 먼저 만들고, 동시 --login-concurrency 개(기본 4)가 접속·로그인·닫기를 되풀이 -- 초당 로그인 수와 loginMs
//
// 측정 구간(12-07 4차 리뷰 C1-02): --duration 은 준비가 끝난 뒤의 측정 시간이다. 준비 = 전원 입장(+ gather 는 모이는 원 도착, handoff 는 경계 옆
// 첫 목표 도착, login 은 계정 만들기). 준비가 끝나면 --warmup 초(기본 0) 더 기다린 뒤 "[stress] measure-start <시각>"을 찍고 그때부터 지연 표본을
// 세며, --duration 초 뒤 "[stress] measure-end <시각>"을 찍고 끝낸다. --prepare-timeout 초(기본 60) 안에 준비가 안 끝나면 측정 없이 실패로 끝난다.
// 시각은 서버 로그와 같은 로컬 시각 형식이라 Scripts/perf.ps1 이 서버 [Perf] 줄·자원 표본을 같은 구간으로 자른다.
var options = Options.Parse(args);
Console.OutputEncoding = System.Text.Encoding.UTF8;

// 데이터 테이블은 서버·클라이언트와 같은 Shared/Data/*.csv 를 같은 검사로 읽는다(GameData, Shared/Schema/game-data.yml). 틀리거나 없으면 봇을 띄우지 않는다.
// 존 격자(ZoneLayout)·직업·기술·레벨이 다 여기서 온다. 모델 파일 검사는 클라이언트만 한다.
try
{
    GameClient.Net.GameData.Load(options.DataDir);

    // 테스트 몹(ai = dummy)은 때리지 않는다. 죽지 않아 봇이 몰려 계속 때리면 공격 통지가 수십 배로 늘어 부하 모양이 바뀐다
    // (Docs/zone-boundary-combat.html 6절: 받은 바이트 +196%).
    Bot.IgnoredMonsterTemplates = GameClient.Net.GameData.Instance.GetAll<GameClient.Net.MonsterLook>()
        .Where(look => look.Ai == GameClient.Net.MonsterAi.Dummy).Select(look => (int)look.Id).ToHashSet();

    // 직업은 Shared/Data/classes.csv(기술 수치는 skills.csv 에서 채운 것). 봇은 번호대로 번갈아 고른다(짝수 기사, 홀수 마법사).
    Bot.Classes = GameClient.Net.GameData.Instance.ClassTable.All.OrderBy(spec => spec.Id).ToList();
}
catch (InvalidDataException ex)
{
    Console.Error.WriteLine($"[stress] 데이터 테이블 오류: {ex.Message}");
    return 1;
}

// --gather 를 비웠으면 첫 존 가운데(존 표를 읽은 뒤라야 안다).
if (float.IsNaN(options.GatherAt.X))
{
    options = options with { GatherAt = GameClient.Net.ZoneLayout.CenterOf(GameClient.Net.ZoneLayout.Ids[0]) };
}
Console.WriteLine($"[stress] 서버 {options.Server}, 모드 {options.Mode}, 봇 {options.Bots}개, {options.Duration}초, 접두사 {options.Prefix}, 초당 접속 {options.RampPerSecond}, 기술 {options.Skills}");
if (options.Mode == "login")
{
    return await LoginBench.RunAsync(options).ConfigureAwait(false);
}

if (options.Mode == "gather")
{
    Console.WriteLine($"[stress] gather 지점 ({options.GatherAt.X:F0},{options.GatherAt.Y:F0}) 존 {GameClient.Net.ZoneLayout.ZoneIdOf(options.GatherAt.X, options.GatherAt.Y)}");
}
else if (options.Mode == "handoff")
{
    var (west, east, boundaryX, _) = Bot.HandoffBoundary();
    Console.WriteLine($"[stress] handoff 경계 x={boundaryX:F0} (존 {west} <-> 존 {east}), {options.HandoffEvery}초마다 방향을 바꾼다");
}

// 끝낼 때는 두 단계다: 새 요청을 멈추고(stopActing) 2초 동안 남은 결과를 받은 뒤 연결을 닫는다(stop).
// stopActing 은 측정 구간이 열린 뒤 --duration 초에 온다(아래 MeasureLoop). 오면 측정 구간도 닫는다.
using var stopActing = new CancellationTokenSource();
using var stop = new CancellationTokenSource();
stopActing.Token.Register(() =>
{
    Stats.MarkMeasureEnd();
    stop.CancelAfter(TimeSpan.FromSeconds(2));
});
Console.CancelKeyPress += (_, e) =>
{
    e.Cancel = true;
    stopActing.Cancel();
};

var bots = Enumerable.Range(0, options.Bots).Select(index => new Bot(index, $"{options.Prefix}{index}", options)).ToList();
var tasks = new List<Task>();
var clock = Stopwatch.StartNew();
var report = Task.Run(() => ReportLoop(bots, options, clock, stopActing.Token));
var measure = Task.Run(() => MeasureLoop(bots, options, stopActing));

// 한꺼번에 붙으면 로그인(DB)이 몰린다. 초당 RampPerSecond 개씩 띄운다.
foreach (var bot in bots)
{
    if (stopActing.IsCancellationRequested)
    {
        break;
    }

    tasks.Add(Task.Run(() => bot.RunAsync(stopActing.Token, stop.Token)));
    await Task.Delay(TimeSpan.FromSeconds(1.0 / options.RampPerSecond)).ConfigureAwait(false);
}

await Task.WhenAll(tasks).ConfigureAwait(false);
stopActing.Cancel();   // 봇이 모두 먼저 끝났으면(접속 실패 등) 준비 기다리기·보고를 멈춘다
await report.ConfigureAwait(false);
var prepared = await measure.ConfigureAwait(false);

// 끝날 때는 봇이 멈춰 있어 공백이 0이다. 실행 중에 본 가장 긴 공백으로 판정한다.
var maxSilent = Math.Max(Stats.MaxSilentSeconds, bots.Max(bot => bot.SilentSeconds));
Console.WriteLine();
Console.WriteLine($"[stress] 끝 {clock.Elapsed.TotalSeconds:F0}초 -- {Line(bots, options)}");
Console.WriteLine($"[stress] 끊김 이유: {Join(Stats.CloseReasons)}");
Console.WriteLine($"[stress] 직업(서버가 알려 준 것:수): {Join(Stats.Classes)}");
Console.WriteLine($"[stress] 줍기 거절(오류 코드:수): {Join(Stats.PickupRejected)}");
Console.WriteLine($"[stress] 결과 없이 버린 줍기(지연 짝 맞추기, 5초): {Stats.PickupsLost}");

// DB 와 맞춰 볼 값. 이번 실행 계정(접두사)만 세면 DB 의 합과 같아야 한다.
var goldBots = bots.Where(bot => bot.Gold >= 0).ToList();
var items = bots.SelectMany(bot => bot.Items).GroupBy(pair => pair.Key).OrderBy(group => group.Key)
    .Select(group => $"{(int)group.Key}:{group.Sum(pair => pair.Value)}");
Console.WriteLine($"[stress] 봇이 받은 결과 -- 골드 합 {goldBots.Sum(bot => bot.Gold)}(봇 {goldBots.Count}명), 아이템(종류:개수) {string.Join(",", items)}");
var levelBots = bots.Where(bot => bot.Level.Level > 0).ToList();
var levels = levelBots.GroupBy(bot => bot.Level.Level).OrderBy(group => group.Key).Select(group => $"{group.Key}:{group.Count()}");
Console.WriteLine($"[stress] 레벨 -- 레벨 합 {levelBots.Sum(bot => bot.Level.Level)}, 경험치 합 {levelBots.Sum(bot => (long)bot.Level.Exp)}(봇 {levelBots.Count}명), " +
                  $"레벨:명 {string.Join(",", levels)}, 경험치 태스크 {Stats.ExpGrants}, 레벨 업 {Stats.LevelUps}");
Console.WriteLine($"[stress] DB 확인: Tools/StressBot/check-db.ps1 -Prefix {options.Prefix}");
if (options.Mode == "gather")
{
    Console.WriteLine($"[stress] gather 받는 쪽 채팅 지연 chatMs {Stats.ChatLatency.Total()} (보낸 채팅 {Stats.Chats}, 받은 남의 채팅 {Stats.StampedChatsIn})");
}
else if (options.Mode == "handoff")
{
    Console.WriteLine($"[stress] handoff 존 이동 지연 handoffMs {Stats.HandoffLatency.Total()} (존 이동 {Stats.Handoffs}, 응답 없음 {Stats.HandoffsLost})");
}

// 시험 중에 서버가 끊은 연결도 실패다(끝낼 때 봇이 스스로 닫는 것은 세지 않는다).
var failed = !prepared || Stats.Entered < options.Bots || maxSilent > options.StallSeconds || Stats.Disconnected > 0;
Console.WriteLine(failed
    ? $"[stress] 실패: 준비 {(prepared ? "끝" : "못 끝냄(측정 없음)")}, 입장 {Stats.Entered}/{options.Bots}, 이동 확인 최대 공백 {maxSilent:F1}초, 끊김 {Stats.Disconnected}"
    : "[stress] 통과");
return failed ? 1 : 0;

// 전원이 준비되면(Bot.Ready) --warmup 초 뒤 측정 구간을 열고 --duration 초 뒤 stopActing 을 건다. 준비가 --prepare-timeout 초 안에 안 끝나거나
// 그 전에 끝내라는 신호(Ctrl+C, 봇이 모두 끝남)가 오면 측정 없이 false.
static async Task<bool> MeasureLoop(List<Bot> bots, Options options, CancellationTokenSource stopActing)
{
    var prepareClock = Stopwatch.StartNew();
    try
    {
        while (!bots.All(bot => bot.Ready))
        {
            if (prepareClock.Elapsed.TotalSeconds > options.PrepareTimeoutSeconds)
            {
                Console.WriteLine($"[stress] 준비 시간 초과 {options.PrepareTimeoutSeconds:F0}초: 준비 {bots.Count(bot => bot.Ready)}/{bots.Count}, 입장 {Stats.Entered}");
                stopActing.Cancel();
                return false;
            }

            await Task.Delay(TimeSpan.FromMilliseconds(100), stopActing.Token).ConfigureAwait(false);
        }

        Console.WriteLine($"[stress] 준비 끝 {prepareClock.Elapsed.TotalSeconds:F1}초(전원 {bots.Count}), 워밍업 {options.WarmupSeconds:F0}초");
        if (options.WarmupSeconds > 0)
        {
            await Task.Delay(TimeSpan.FromSeconds(options.WarmupSeconds), stopActing.Token).ConfigureAwait(false);
        }

        Stats.MarkMeasureStart();
        stopActing.CancelAfter(TimeSpan.FromSeconds(options.Duration));
        return true;
    }
    catch (OperationCanceledException)
    {
        return false;
    }
}

static async Task ReportLoop(List<Bot> bots, Options options, Stopwatch clock, CancellationToken stop)
{
    try
    {
        while (!stop.IsCancellationRequested)
        {
            await Task.Delay(TimeSpan.FromSeconds(options.ReportSeconds), stop).ConfigureAwait(false);
            var stalled = bots.Where(bot => bot.SilentSeconds > options.StallSeconds).ToList();
            Stats.MaxSilentSeconds = Math.Max(Stats.MaxSilentSeconds, bots.Max(bot => bot.SilentSeconds));
            // 봇은 0.1초마다 받은 것을 꺼내므로 이 값은 0.1초 단위로 뭉툭하다(평균 100 근처가 정상). 레인이 멈추면 크게 뛴다.
            var (avgMs, maxMs, count) = Stats.TakePickupLatency();
            var measured = options.Mode switch
            {
                "gather" => $" chatMs {Stats.ChatLatency.Take()}",
                "handoff" => $" handoffMs {Stats.HandoffLatency.Take()}",
                _ => "",
            };
            Console.WriteLine($"[stress] {clock.Elapsed.TotalSeconds,4:F0}s {Line(bots, options)} " +
                              $"pickupMs={avgMs:F1}/{maxMs:F0}(n={count}){measured}");
            if (stalled.Count > 0)
            {
                Console.WriteLine($"[stress] STALL 봇 {stalled.Count}개가 {options.StallSeconds}초 넘게 이동 확인을 못 받았다 " +
                                  $"(최대 {stalled.Max(bot => bot.SilentSeconds):F1}초, 예: #{string.Join(",#", stalled.Take(5).Select(bot => bot.Index))})");
            }
        }
    }
    catch (OperationCanceledException)
    {
    }
}

static string Line(List<Bot> bots, Options options) =>
    $"conn={Stats.Connected} login={Stats.LoggedIn} loginRetries={Stats.LoginRetries} entered={Stats.Entered} drop={Stats.Disconnected} pings={Stats.PingsSent} " +
    $"in={Stats.PacketsIn} bytesIn={Stats.BytesIn} attackNotifies={Stats.AttackNotifies} out={Stats.PacketsOut} handoffs={Stats.Handoffs} attacks={Stats.Attacks} hits={Stats.Hits} " +
    $"kills={Stats.Kills} deaths={Stats.Deaths} loots={Stats.LootsSeen} pickups={Stats.PickupsSent} " +
    $"gold={Stats.PickedGold} items={Stats.PickedItems} grantedGold={Stats.GrantedGold} grantedItems={Stats.GrantedItems} expGrants={Stats.ExpGrants} levelUps={Stats.LevelUps} " +
    $"reflects={Stats.ReflectsUsed} reflectKills={Stats.ReflectKills} rejected={Stats.AttackRejected} cooldownRejected={Stats.AttackCooldownRejected} " +
    $"skillNotifies={Stats.SkillNotifies} castsCanceled={Stats.CastsCanceled} othersAttacks={Stats.OthersAttacks} warned={Stats.WarnedAttacks} " +
    $"leadMs={(Stats.WarnedAttacks > 0 ? (double)Stats.LeadSumMs / Stats.WarnedAttacks : 0):F0}";

static string Join<TKey>(System.Collections.Concurrent.ConcurrentDictionary<TKey, long> map) where TKey : notnull =>
    map.IsEmpty ? "-" : string.Join(", ", map.OrderBy(pair => pair.Key).Select(pair => $"{pair.Key}:{pair.Value}"));

namespace StressBot
{
    public sealed record Options(
        string Server, int Bots, int Duration, string Prefix, string Password, double RampPerSecond,
        double ReportSeconds, double StallSeconds, double CrossZoneChance, bool Chat, string DataDir, string Skills,
        int IdleBots, bool Ping, string Mode, (float X, float Y) GatherAt, double HandoffEvery, int LoginConcurrency,
        double WarmupSeconds, double PrepareTimeoutSeconds)
    {
        public static Options Parse(string[] args)
        {
            string Value(string key, string fallback) =>
                args.FirstOrDefault(a => a.StartsWith($"--{key}=", StringComparison.Ordinal))?[(key.Length + 3)..] ?? fallback;

            return new Options(
                Value("server", "127.0.0.1:9000"),
                int.Parse(Value("bots", "100")),
                int.Parse(Value("duration", "120")),
                // 실행마다 새 계정. 이름 상한(32자) 안에 들어간다.
                Value("prefix", $"sb{DateTime.Now:MMddHHmmss}_"),
                Value("password", "test1234"),
                double.Parse(Value("ramp", "50")),
                double.Parse(Value("report", "5")),
                double.Parse(Value("stall", "3")),
                double.Parse(Value("cross", "0.2")),
                !args.Contains("--no-chat"),
                Value("data", FindDataDir()),
                // all = 직업 기술 셋 다(시전 중엔 서서 기다린다), basic = 기본 공격(첫 기술)만 -- 통지 형식 변화와 새 행동의 비용을 나눠 잰다.
                Value("skills", "all") is "basic" ? "basic" : "all",
                int.Parse(Value("idle", "0")),
                !args.Contains("--no-ping"),
                ParseMode(Value("mode", "wander")),
                ParseGather(Value("gather", "")),
                double.Parse(Value("handoff-every", "5")),
                int.Parse(Value("login-concurrency", "4")),
                double.Parse(Value("warmup", "0"), System.Globalization.CultureInfo.InvariantCulture),
                double.Parse(Value("prepare-timeout", "60"), System.Globalization.CultureInfo.InvariantCulture));
        }

        private static string ParseMode(string mode) => mode is "wander" or "gather" or "handoff" or "login"
            ? mode
            : throw new ArgumentException($"--mode={mode} 은 모른다(wander, gather, handoff, login)");

        // "x,y". 비우면 NaN -- 존 표를 읽은 뒤 첫 존 가운데로 채운다(Program 위쪽).
        private static (float X, float Y) ParseGather(string text)
        {
            if (text.Length == 0)
            {
                return (float.NaN, float.NaN);
            }

            var parts = text.Split(',');
            return (float.Parse(parts[0], System.Globalization.CultureInfo.InvariantCulture),
                    float.Parse(parts[1], System.Globalization.CultureInfo.InvariantCulture));
        }

        // 저장소 Shared/Data/. 지금 폴더나 실행 파일 폴더에서 위로 올라가며 찾는다(dotnet run 은 저장소 뿌리에서, exe 는 .out/bin 아래에서 뜬다).
        private static string FindDataDir()
        {
            foreach (var start in new[] { Directory.GetCurrentDirectory(), AppContext.BaseDirectory })
            {
                for (var dir = new DirectoryInfo(start); dir is not null; dir = dir.Parent)
                {
                    var candidate = Path.Combine(dir.FullName, "Shared", "Data");
                    if (File.Exists(Path.Combine(candidate, "zones.csv")))
                    {
                        return candidate;
                    }
                }
            }

            return Path.Combine("Shared", "Data");
        }
    }
}
