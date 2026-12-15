using System.Globalization;
using System.Numerics;

namespace StressBot
{
    public sealed record Options(
        string Server, Int32 Bots, Int32 Duration, string Prefix, string Password, double RampPerSecond,
        double ReportSeconds, double StallSeconds, double CrossZoneChance, bool IsChatEnabled, string DataDir,
        string Skills,
        Int32 IdleBots, bool IsPingEnabled, string Mode, (float X, float Y) GatherAt, double HandoffEvery,
        Int32 LoginConcurrency, double WarmupSeconds, double PrepareTimeoutSeconds, UInt32 HomeZone)
    {
        // "--" 와 "=" 글자 수(--key=값 에서 값 앞까지 = key 길이 + 이것)
        private const Int32 FlagSyntaxChars = 3;

        public static Options Parse(string[] args)
        {
            string Value(string key, string fallback) =>
                args.FirstOrDefault(a => a.StartsWith($"--{key}=", StringComparison.Ordinal))
                    ?[(key.Length + FlagSyntaxChars)..]
                    ?? fallback;

            // Parse 의 FormatException·OverflowException 은 ArgumentException 이 아니라 Program.cs 의 인자 오류 catch 를 지나친다.
            // NumberStyles.Float: 기본값(AllowThousands)이면 "0,5" 가 오류 없이 5 로 읽힌다.
            T ParseNumber<T>(string key, string fallback) where T : INumber<T>
            {
                var text = Value(key, fallback);
                return T.TryParse(text, NumberStyles.Float, CultureInfo.InvariantCulture, out var value)
                    ? value
                    : throw new ArgumentException($"--{key}={text} 은 {typeof(T).Name} 수여야 한다");
            }

            return new Options(
                Value("server", "127.0.0.1:9000"),
                ParseNumber<Int32>("bots", "100"),
                ParseNumber<Int32>("duration", "120"),
                // 실행마다 새 계정(DB 합계 비교). 이름 상한(32자) 안에 들어간다.
                Value("prefix", $"sb{DateTime.Now:MMddHHmmss}_"),
                Value("password", "test1234"),
                RampSchedule.ParseRate(Value("ramp", "50")),
                ParseNumber<double>("report", "5"),
                ParseNumber<double>("stall", "3"),
                ParseNumber<double>("cross", "0.2"),
                !args.Contains("--no-chat"),
                Value("data", FindDataDir()),
                // all = 직업 기술 셋 다(시전 중엔 서서 기다린다), basic = 기본 공격(첫 기술)만 -- 통지 형식 변화와 새 행동의 비용을 나눠 잰다.
                Value("skills", "all") is "basic" ? "basic" : "all",
                ParseNumber<Int32>("idle", "0"),
                !args.Contains("--no-ping"),
                ParseMode(Value("mode", "wander")),
                ParseGather(Value("gather", "")),
                ParseNumber<double>("handoff-every", "5"),
                ParseNumber<Int32>("login-concurrency", "4"),
                ParseNumber<double>("warmup", "0"),
                ParseNumber<double>("prepare-timeout", "60"),
                // 0 = 지금 있는 존 안에서 돌아다닌다. 입장 존(마을)에는 몬스터가 없어 사냥 부하는 사냥터 번호를 준다(예: 5 학살 숲).
                ParseNumber<UInt32>("home-zone", "0"));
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
            return parts.Length == 2
                   && float.TryParse(parts[0], NumberStyles.Float, CultureInfo.InvariantCulture, out var x)
                   && float.TryParse(parts[1], NumberStyles.Float, CultureInfo.InvariantCulture, out var y)
                ? (x, y)
                : throw new ArgumentException($"--gather={text} 은 x,y 두 수여야 한다");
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
