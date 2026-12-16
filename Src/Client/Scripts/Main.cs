using GameClient.Game;
using GameClient.Net;
using GameClient.Sandbox;
using GameClient.Ui;
using Godot;

namespace GameClient;

/// <summary>받은 패킷은 메인 스레드에서 차례대로 들어온다.</summary>
public interface IPacketScreen
{
    void OnPacket(InboundPacket packet);
    void OnLinkClosed(string reason);
}

public readonly record struct LoginInfo(Int64 PlayerId, string Name, CharacterClass Class, Packets.LevelInfo Level);

/// <summary>실행 인자(<c>-- --name=bot1 --auto --tour</c> 처럼 <c>--</c> 뒤에). 창 여러 개를 자동으로 돌려 서버를 확인할 때만 쓴다.</summary>
public sealed record ClientOptions(
    string Server, string Name, string Password, bool IsAutoLoginEnabled, bool IsTourEnabled,
    string? ShotPath, double ShotAfter, double QuitAfter, (float X, float Y)? Goto = null, bool IsAoiEnabled = true,
    string Open = "", Int32 SendMail = 0, bool IsFightEnabled = false, bool IsPvpEnabled = false,
    string Class = "knight",
    bool IsReflectEnabled = false,
    bool IsOfflineDemoEnabled = false, bool IsBotPanelEnabled = false, bool IsShopDemoEnabled = false,
    double FpsLogSeconds = 0,
    bool IsSandboxEnabled = false, bool IsSandboxDemoEnabled = false, Int32 LagMs = 0, bool IsDodgeEnabled = false)
{
    // "--" 와 "="
    private const Int32 FlagSyntaxChars = 3;
    private const Int32 DefaultShotAfterSeconds = 8;
    private const Int32 MaxSendMail = 10;
    private const Int32 MaxLagMs = 2000;

    public static ClientOptions Parse(string[] args)
    {
        string Value(string key, string fallback) =>
            args.FirstOrDefault(a => a.StartsWith($"--{key}=", StringComparison.Ordinal))
                ?[(key.Length + FlagSyntaxChars)..] ?? fallback;

        return new ClientOptions(
            Value("server", "127.0.0.1:9000"),
            Value("name", string.Empty),
            Value("password", "test1234"),
            args.Contains("--auto"),
            args.Contains("--tour"),
            Value("shot", string.Empty) is { Length: > 0 } shot ? shot : null,
            double.TryParse(Value("shot-after", "8"), out var shotAfter) ? shotAfter : DefaultShotAfterSeconds,
            double.TryParse(Value("quit-after", "0"), out var quitAfter) ? quitAfter : 0,
            ParsePoint(Value("goto", string.Empty)),
            // 시야 격자(F3)를 끈 채 시작 = 평소 카메라
            !args.Contains("--no-aoi"),
            // bag | mail | skills: 스크린샷 확인용으로 그 창을 연 채 시작
            Value("open", string.Empty),
            // 입장 때 나에게 우편 N통(확인용)
            Int32.TryParse(Value("send-mail", "0"), out var sendMail) ? Math.Clamp(sendMail, 0, MaxSendMail) : 0,
            // 순회하지 않고 가장 가까운 대상을 자동으로 때린다(--goto 로 선 자리, 기본 공격이 닿지 않으면 다가간다)
            args.Contains("--fight"),
            // PvP(P)를 켠 채 시작
            args.Contains("--pvp"),
            // 새 이름일 때 자동 로그인이 고를 직업(knight | mage). ask = 직업 선택 화면에서 멈춘다(스크린샷용)
            Value("class", "knight"),
            // 반사 처치를 쓸 수 있을 때마다 몬스터가 가까우면 저절로 켠다(사냥터 확인용, Docs/farming.html)
            args.Contains("--reflect"),
            // 입장하면 경로 지점 4개를 걸어가며 찍고 오프라인 모드를 시작한다(Scripts/demo-offline.ps1, Docs/offline-mode.html)
            args.Contains("--offline-demo"),
            // 봇 행동 트리 패널(F7)을 켠 채 시작
            args.Contains("--bot-panel"),
            // 입장하면 상점까지 걸어가 물약을 사고, 기술로 MP 를 쓰고, 물약을 먹고, 하나를 판다(Docs/npc-shop.html)
            args.Contains("--shop-demo"),
            // N초마다 "[client] fps" 한 줄(부하 측정에서 렌더링이 버티는지 본다). 0 = 끔
            double.TryParse(Value("fps-log", "0"), System.Globalization.CultureInfo.InvariantCulture, out var fpsLog)
                ? Math.Max(fpsLog, 0) : 0,
            // 서버 없이 전투 손맛 맞추기(Scripts/Sandbox)
            args.Contains("--sandbox") || args.Contains("--sandbox-demo"),
            // 샌드박스에서 기술 1~9 와 구르기를 저절로 차례로 쓴다
            args.Contains("--sandbox-demo"),
            // 받은 패킷을 이만큼(ms) 늦게 처리한다: 먼 서버를 흉내 내
            // 전투 예측을 본다. 보내기는 늦추지 않는다
            Int32.TryParse(Value("lag-ms", "0"), out var lagMs) ? Math.Clamp(lagMs, 0, MaxLagMs) : 0,
            // 확인용: --fight 로 선 자리에서 2.5초마다 좌우로 번갈아 회피한다
            args.Contains("--dodge"));
    }

    // "x,y" -> 그 자리까지 걸어가 멈춘다(존 경계에 세워 화면을 찍을 때).
    private static (float X, float Y)? ParsePoint(string text)
    {
        var parts = text.Split(',');
        return parts.Length == 2
               && float.TryParse(parts[0], System.Globalization.CultureInfo.InvariantCulture, out var x)
               && float.TryParse(parts[1], System.Globalization.CultureInfo.InvariantCulture, out var y)
            ? (x, y)
            : null;
    }
}

/// <summary>네트워크 스레드는 수신 큐에 넣기만 하고, 매 프레임 여기서 비워 화면에 넘긴다: 게임 상태는 메인 스레드 하나만 만진다.</summary>
public partial class Main : Node
{
    // 한 프레임을 오래 붙잡지 않게 패킷 처리 수에 상한을 둔다(남은 것은 다음 프레임).
    private const Int32 MaxPacketsPerFrame = 512;
    private const Int32 MsPerSecond = 1000;

    private Node? _screen;
    private bool _isClosedReported;
    private double _elapsed;
    // --lag-ms 로 붙잡아 둔 받은 패킷(받은 순서 그대로)
    private readonly Queue<InboundPacket> _delayedPackets = new();
    private bool _isShotTaken;
    private PingTimer? _pingTimer;
    private double _nextFpsLogAt;
    private double _fpsWindowStart;
    private Int32 _fpsFrames;
    private double _fpsWorstDelta;

    public Theme Theme { get; private set; } = null!;
    public ModelLibrary Models { get; } = new();

    public ClientOptions Options { get; private set; } = null!;
    public GameLink? Link { get; private set; }

    /// <summary>자동 실행이 끝날 때 한 줄로 찍는다(스크립트가 읽는다).</summary>
    public Func<string?>? Summary { get; set; }

    /// <summary>테스트 스크립트가 읽는 로그. 사람이 띄울 때도 콘솔에 남는다.</summary>
    public static void Log(string message) => GD.Print($"[client] {message}");

    public override void _Ready()
    {
        Theme = UiKit.CreateTheme();
        Options = ClientOptions.Parse(OS.GetCmdlineUserArgs());

        // 화면보다 먼저 읽는다: 틀리면 파일:줄을 남기고 끝낸다(서버와 같다).
        try
        {
            GameData.Load(GameData.DefaultDir);
        }
        catch (Exception ex) when (ex is InvalidDataException or IOException)
        {
            GD.PushError($"데이터 테이블 오류: {ex.Message}");
            Log($"데이터 테이블 오류: {ex.Message}");
            GetTree().Quit(1);
            return;
        }

        if (Options.IsSandboxEnabled)
        {
            Switch(new CombatSandbox(this));
            return;
        }

        ShowLogin(string.Empty);
    }

    public override void _Process(double delta)
    {
        RunTestTimers(delta);
        if (Link is not { } link)
        {
            return;
        }

        // 화면과 상관없이 여기서 보낸다: 서버는 로그인 전에도 13초(world.cfg keepalive.timeout_ms) 동안 패킷이 없으면 끊는다.
        if (link.IsConnected && _pingTimer is { } ping && ping.TryTakePing(_elapsed, isInZone: _screen is WorldScreen))
        {
            link.Send(PacketId.C2WPing, new Packets.C2WPing().ToBytes());
        }

        for (var count = 0; count < MaxPacketsPerFrame && TryDequeuePacket(link, out var packet); count++)
        {
            (_screen as IPacketScreen)?.OnPacket(packet);
            if (!ReferenceEquals(Link, link))
            {
                // 처리 중에 화면이 연결을 바꿨다
                return;
            }
        }

        if (link.ClosedReason is { } reason && !_isClosedReported)
        {
            _isClosedReported = true;
            Log($"연결 끊김: {reason}");
            (_screen as IPacketScreen)?.OnLinkClosed(reason);
        }
    }

    public override void _ExitTree() => Link?.Dispose();

    private bool TryDequeuePacket(GameLink link, out InboundPacket packet)
    {
        if (Options.LagMs == 0)
        {
            return link.TryDequeue(out packet);
        }

        while (link.TryDequeue(out var received))
        {
            _delayedPackets.Enqueue(received);
        }

        // 받은 시각(수신 Task 가 찍음)부터 재므로 프레임이 느려도 지연이 더 붙지 않는다.
        if (_delayedPackets.TryPeek(out packet)
            && System.Diagnostics.Stopwatch.GetElapsedTime(packet.ReceivedAt).TotalMilliseconds >= Options.LagMs)
        {
            _delayedPackets.Dequeue();
            return true;
        }

        packet = default;
        return false;
    }

    public void Attach(GameLink link)
    {
        Link?.Dispose();
        // 옛 연결에서 붙잡아 둔 패킷을 새 화면에 넘기지 않는다
        _delayedPackets.Clear();
        Link = link;
        _isClosedReported = false;
        _pingTimer = new PingTimer(_elapsed);
    }

    public void Detach()
    {
        Link?.Dispose();
        Link = null;
        _pingTimer = null;
    }

    /// <summary>오프라인 모드로 넘긴 뒤 로그인 화면이 다시 자동 로그인하면 봇이 밀려난다.</summary>
    public void StopAutoLogin() => Options = Options with { IsAutoLoginEnabled = false };

    public void ShowLogin(string message)
    {
        Detach();
        Switch(new LoginScreen(this, message));
    }

    public void ShowWorld(LoginInfo login) => Switch(new WorldScreen(this, login));

    /// <summary>
    /// 없는 이름이라 서버가 직업을 고르라고 했다(<see cref="ErrorText.ClassRequired"/>). 연결은 그대로 둔다:
    /// 고르면 같은 연결로 직업을 붙여 다시 보낸다.
    /// </summary>
    public void ShowClassSelect(string server, string name, string password) =>
        Switch(new ClassSelectScreen(this, server, name, password));

    private void Switch(Node screen)
    {
        _screen?.QueueFree();
        _screen = screen;
        AddChild(screen);
    }

    private void RunTestTimers(double delta)
    {
        _elapsed += delta;
        if (Options.FpsLogSeconds > 0)
        {
            _fpsFrames++;
            _fpsWorstDelta = Math.Max(_fpsWorstDelta, delta);
            if (_elapsed >= _nextFpsLogAt)
            {
                var span = _elapsed - _fpsWindowStart;
                Log(string.Create(System.Globalization.CultureInfo.InvariantCulture,
                    $"fps {Engine.GetFramesPerSecond():F0} avg={(span > 0 ? _fpsFrames / span : 0):F1} " +
                    $"worstMs={_fpsWorstDelta * MsPerSecond:F1} " +
                    $"{(_screen as WorldScreen)?.VisibleUnitCounts ?? "players=0 monsters=0 loots=0"} " +
                    $"t={_elapsed:F0}"));
                _fpsFrames = 0;
                _fpsWorstDelta = 0;
                _fpsWindowStart = _elapsed;
                _nextFpsLogAt = _elapsed + Options.FpsLogSeconds;
            }
        }

        if (Options.ShotPath is { } path && !_isShotTaken && _elapsed >= Options.ShotAfter)
        {
            _isShotTaken = true;
            var error = GetViewport().GetTexture().GetImage().SavePng(path);
            Log(error == Error.Ok ? $"화면 저장: {path}" : $"화면 저장 실패: {error}");
        }

        if (Options.QuitAfter > 0 && _elapsed >= Options.QuitAfter)
        {
            Options = Options with { QuitAfter = 0 };
            var summary = Summary?.Invoke();
            Log($"요약 {summary ?? "월드 입장 못 함"}");
            GetTree().Quit(summary is null ? 1 : 0);
        }
    }
}
