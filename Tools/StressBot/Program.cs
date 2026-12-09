using System.Diagnostics;
using StressBot;

// 서버 부하 봇(사용 설명서: CLAUDE.md·Scripts/perf.ps1 이 여기를 가리킨다).
//   dotnet run -c Release --project Tools/StressBot -- --bots=200 --duration=300
// 계정은 실행마다 새 접두사라 끝에 찍는 골드·아이템 합을 DB 합계와 그대로 비교한다. 움직이는 봇이 이동 확인을 --stall 초 넘게 못 받으면 STALL(그때 서버 덤프).
//
//   --idle=N    앞 N개는 로그인 뒤 ping 만 -- 조용한 봇이 끊기지 않는지 본다(서버는 13초 무패킷이면 끊는다)
//   --home-zone=N  wander 에서 존 안을 돌 때 지금 존 대신 존 N 안을 고른다(들어가자마자 그 존으로 걸어가고, 준비 = 전원이 존 N 입장).
//                  --cross(기본 0.2) 확률로는 여전히 월드 아무 지점을 고르므로 그 존 안에만 두려면 --cross=0 을 같이 준다. 0(기본) = 지금 존
//   --no-ping   ping 을 안 보낸다. --idle 과 같이 쓰면 무패킷 시간 초과 끊김을 본다(끊김이 생기므로 "실패"로 끝난다)
// 306 이면 0.5초 뒤 같은 연결로 다시 로그인한다(Net/LoginRetry.cs, 상한 10번·10초, 집계 loginRetries, 넘거나 다른 오류면 끊김 이유 "login error N"). 그래서 같은 --prefix 로 겹쳐 돌리면 뒤 실행이 앞 실행 봇을 밀어낸다(앞 실행은 drop).
//
// --mode(기본 wander = 돌아다니며 몬스터 공격·룻 줍기, 5초마다 집계 한 줄). 결과 모으기는 Scripts/perf.ps1.
//   gather   전원이 한 점(--gather=x,y, 기본 첫 존 가운데)에 모여 1초마다 이동, 2초마다 보낸 시각을 실은 채팅 -- 받는 봇이 chatMs 를 잰다(공격·줍기 없음)
//   handoff  전원이 첫 존과 오른쪽 존의 경계(± 3, 세로는 봇마다 ±40 안)를 --handoff-every 초(기본 5)마다 같이 넘는다 -- handoffMs(경계 넘는 이동 → 새 존 입장 통지, 공격·줍기·채팅 없음)
//   login    계정 --bots 개를 먼저 만들고, 동시 --login-concurrency 개(기본 4)가 접속·로그인·닫기를 되풀이 -- 초당 로그인 수와 loginMs
// --duration 은 준비(전원 입장 + gather 원 도착·handoff 첫 목표 도착·wander --home-zone 그 존 입장, login 은 계정 만들기) 뒤 --warmup 초(기본 0) 다음의 측정 시간이고, 지연 표본은
// measure-start ~ measure-end 안에서만 센다. 시각은 서버 로그와 같은 형식이라 perf.ps1 이 [Perf] 줄을 같은 구간으로 자른다. --prepare-timeout(60)초 넘으면 측정 없이 실패.
var options = Options.Parse(args);
Console.OutputEncoding = System.Text.Encoding.UTF8;

// 서버와 같은 Shared/Data/*.csv 를 같은 검사로 읽는다. 틀리면 봇을 띄우지 않는다.
try
{
    GameClient.Net.GameData.Load(options.DataDir);

    // 테스트 몹(ai = dummy)은 때리지 않는다. 죽지 않아 봇이 몰려 계속 때리면 공격 통지가 수십 배로 늘어 부하 모양이 바뀐다
    // (Docs/zone-boundary-combat.html 6절: 받은 바이트 +196%).
    Bot.IgnoredMonsterTemplates = GameClient.Net.GameData.Instance.GetAll<GameClient.Net.MonsterLook>()
        .Where(look => look.Ai == GameClient.Net.MonsterAi.Dummy).Select(look => (int)look.Id).ToHashSet();

    Bot.Classes = GameClient.Net.GameData.Instance.ClassTable.All.OrderBy(spec => spec.Id).ToList();
}
catch (InvalidDataException ex)
{
    Console.Error.WriteLine($"[stress] 데이터 테이블 오류: {ex.Message}");
    return 1;
}

if (options.HomeZone != 0 && !GameClient.Net.ZoneLayout.IsValid(options.HomeZone))
{
    Console.Error.WriteLine($"[stress] --home-zone={options.HomeZone} 은 zones.csv 에 없다");
    return 1;
}

// 존 표를 읽은 뒤라야 첫 존 가운데를 안다.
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

// 두 단계로 끝낸다: 새 요청을 멈추고(stopActing) 2초 동안 남은 결과를 받은 뒤 닫는다(stop) -- 결과를 다 받아야 DB 합계와 맞는다.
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

// 한꺼번에 붙으면 로그인(DB)이 몰린다.
// 간격마다 Delay 하면 Windows 타이머 해상도(약 15.6ms)로 깨어나 --ramp=50 이 초당 약 32명이 된다.
// 그래서 i 번째 봇은 "시작 + i / ramp" 시각까지만 기다리고, 늦었으면 바로 붙여 평균 속도를 맞춘다.
var rampClock = Stopwatch.StartNew();
for (var index = 0; index < bots.Count; ++index)
{
    if (stopActing.IsCancellationRequested)
    {
        break;
    }

    var bot = bots[index];
    tasks.Add(Task.Run(() => bot.RunAsync(stopActing.Token, stop.Token)));
    var wait = TimeSpan.FromSeconds((index + 1) / options.RampPerSecond) - rampClock.Elapsed;
    if (wait > TimeSpan.Zero)
    {
        await Task.Delay(wait).ConfigureAwait(false);
    }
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
Console.WriteLine($"[stress] 이동 거절(서버 보정, 이유:수): {Join(Stats.MoveCorrectReasons)} (보낸 이동 {Stats.MovesSent})");
Console.WriteLine($"[stress] 결과 없이 버린 줍기(지연 짝 맞추기, 5초): {Stats.PickupsLost}");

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

// false = 측정 없이 끝남(준비 시간 초과, 또는 준비 전에 Ctrl+C·봇이 모두 끝남).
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
    $"kills={Stats.Kills} deaths={Stats.Deaths} moveCorrected={Stats.MoveCorrected} loots={Stats.LootsSeen} pickups={Stats.PickupsSent} " +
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
        double WarmupSeconds, double PrepareTimeoutSeconds, uint HomeZone)
    {
        public static Options Parse(string[] args)
        {
            string Value(string key, string fallback) =>
                args.FirstOrDefault(a => a.StartsWith($"--{key}=", StringComparison.Ordinal))?[(key.Length + 3)..] ?? fallback;

            return new Options(
                Value("server", "127.0.0.1:9000"),
                int.Parse(Value("bots", "100")),
                int.Parse(Value("duration", "120")),
                // 실행마다 새 계정(DB 합계 비교). 이름 상한(32자) 안에 들어간다.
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
                double.Parse(Value("prepare-timeout", "60"), System.Globalization.CultureInfo.InvariantCulture),
                // 0 = 지금 있는 존 안에서 돌아다닌다. 입장 존(마을)에는 몬스터가 없어 사냥 부하는 사냥터 번호를 준다(예: 5 학살 숲).
                uint.Parse(Value("home-zone", "0")));
        }

        private static string ParseMode(string mode) => mode is "wander" or "gather" or "handoff" or "login"
            ? mode
            : throw new ArgumentException($"--mode={mode} 은 모른다(wander, gather, handoff, login)");

        // 비우면 NaN -- 존 표를 읽은 뒤 첫 존 가운데로 채운다.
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

        // 두 곳에서 위로 찾는다: dotnet run 은 저장소 뿌리에서, exe 는 .out/bin 아래에서 뜬다.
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
