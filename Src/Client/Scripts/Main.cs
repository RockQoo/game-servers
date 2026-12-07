using GameClient.Game;
using GameClient.Net;
using GameClient.Ui;
using Godot;

namespace GameClient;

/// <summary>패킷을 받는 화면. 받은 패킷은 메인 스레드에서 차례대로 들어온다.</summary>
public interface IPacketScreen
{
    void OnPacket(InboundPacket packet);
    void OnLinkClosed(string reason);
}

/// <summary>로그인이 확정한 내 정보. 직업은 서버가 DB 에서 읽어 로그인 결과에 실어 준 값이다.</summary>
public readonly record struct LoginInfo(long PlayerId, string Name, CharacterClass Class, Packets.LevelInfo Level);

/// <summary>
/// 실행 인자(<c>-- --name=bot1 --auto --tour</c> 처럼 <c>--</c> 뒤에 준다). 손으로 띄울 때는 하나도 필요 없고,
/// 창 여러 개를 자동으로 돌려 서버를 확인할 때 쓴다.
/// </summary>
public sealed record ClientOptions(
    string Server, string Name, string Password, bool AutoLogin, bool Tour,
    string? ShotPath, double ShotAfter, double QuitAfter, (float X, float Y)? Goto = null, bool Aoi = true,
    string Open = "", int SendMail = 0, bool Fight = false, bool Pvp = false, string Class = "knight", bool Reflect = false)
{
    public static ClientOptions Parse(string[] args)
    {
        string Value(string key, string fallback) =>
            args.FirstOrDefault(a => a.StartsWith($"--{key}=", StringComparison.Ordinal))?[(key.Length + 3)..] ?? fallback;

        return new ClientOptions(
            Value("server", "127.0.0.1:9000"),
            Value("name", string.Empty),
            Value("password", "test1234"),
            args.Contains("--auto"),
            args.Contains("--tour"),
            Value("shot", string.Empty) is { Length: > 0 } shot ? shot : null,
            double.TryParse(Value("shot-after", "8"), out var shotAfter) ? shotAfter : 8,
            double.TryParse(Value("quit-after", "0"), out var quitAfter) ? quitAfter : 0,
            ParsePoint(Value("goto", string.Empty)),
            !args.Contains("--no-aoi"),    // 시야 격자(F3)를 끈 채 시작 = 평소 카메라
            Value("open", string.Empty),   // bag | mail: 스크린샷 확인용으로 그 창을 연 채 시작
            int.TryParse(Value("send-mail", "0"), out var sendMail) ? Math.Clamp(sendMail, 0, 10) : 0,    // 입장 때 나에게 우편 N통(확인용)
            args.Contains("--fight"),      // 순회하지 않고 제자리(--goto)에서 사거리 안의 가장 가까운 대상을 자동으로 때린다(경계 전투 확인용)
            args.Contains("--pvp"),        // PvP(P)를 켠 채 시작
            Value("class", "knight"),      // 새 이름일 때 자동 로그인이 고를 직업(knight | mage). ask = 직업 선택 화면에서 멈춘다(스크린샷용)
            args.Contains("--reflect"));   // 반사 처치(키 4)를 쓸 수 있을 때마다 몬스터가 가까우면 저절로 켠다(사냥터 확인용, Docs/farming.html)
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

/// <summary>
/// 앱의 뿌리 노드. 화면(로그인 → 월드)을 갈아 끼우고, 매 프레임 수신 큐를 비워 지금 화면에 넘긴다.
/// 네트워크 스레드는 큐에 넣기만 하므로 게임 상태는 메인 스레드 하나만 만진다.
/// </summary>
public partial class Main : Node
{
    private Node? screen_;
    private bool closedReported_;
    private double elapsed_;
    private bool shotTaken_;
    private PingTimer? pingTimer_;   // 살아 있다는 알림 주기(로비 3초·존 안 5초). 연결을 붙일 때 새로 만든다

    public Theme Theme { get; private set; } = null!;
    public ModelLibrary Models { get; } = new();

    public ClientOptions Options { get; private set; } = null!;
    public GameLink? Link { get; private set; }

    /// <summary>자동 실행 결과 줄. 끝날 때 한 줄로 찍어 스크립트가 읽게 한다.</summary>
    public Func<string?>? Summary { get; set; }

    /// <summary>테스트 스크립트가 읽는 로그. 사람이 띄울 때도 콘솔에 남는다.</summary>
    public static void Log(string message) => GD.Print($"[client] {message}");

    public override void _Ready()
    {
        Theme = UiKit.CreateTheme();
        Options = ClientOptions.Parse(OS.GetCmdlineUserArgs());

        // 화면을 띄우기 전에 데이터 테이블을 전부 읽고 검사한다. 틀리면 파일:줄을 남기고 끝낸다(서버와 같다).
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

        ShowLogin(string.Empty);
    }

    public override void _Process(double delta)
    {
        RunTestTimers(delta);
        if (Link is not { } link)
        {
            return;
        }

        // 서버는 접속 뒤(로그인 전 포함) 13초(world.cfg keepalive.timeout_ms) 동안 아무 패킷도 없으면 연결을 끊는다. 서 있어도 끊기지 않게 화면과 상관없이 여기서 보낸다.
        if (link.Connected && pingTimer_ is { } ping && ping.Due(elapsed_, inZone: screen_ is WorldScreen))
        {
            link.Send(PacketId.C2WPing, new Packets.C2WPing().ToBytes());
        }

        // 한 프레임에 너무 오래 붙잡지 않게 상한을 둔다. 남은 것은 다음 프레임에 처리한다.
        for (var count = 0; count < 512 && link.TryDequeue(out var packet); count++)
        {
            (screen_ as IPacketScreen)?.OnPacket(packet);
            if (!ReferenceEquals(Link, link))
            {
                return; // 처리 중에 화면이 연결을 바꿨다
            }
        }

        if (link.ClosedReason is { } reason && !closedReported_)
        {
            closedReported_ = true;
            Log($"연결 끊김: {reason}");
            (screen_ as IPacketScreen)?.OnLinkClosed(reason);
        }
    }

    public override void _ExitTree() => Link?.Dispose();

    /// <summary>새 연결을 붙인다. 이전 연결은 닫는다.</summary>
    public void Attach(GameLink link)
    {
        Link?.Dispose();
        Link = link;
        closedReported_ = false;
        pingTimer_ = new PingTimer(elapsed_);
    }

    public void Detach()
    {
        Link?.Dispose();
        Link = null;
        pingTimer_ = null;
    }

    public void ShowLogin(string message)
    {
        Detach();
        Switch(new LoginScreen(this, message));
    }

    public void ShowWorld(LoginInfo login) => Switch(new WorldScreen(this, login));

    /// <summary>
    /// 없는 이름이라 서버가 직업을 고르라고 했다(<see cref="ErrorText.ClassRequired"/>). 연결은 그대로 두고 화면만 바꾼다 --
    /// 고르면 같은 연결로 이름·비밀번호에 직업을 붙여 다시 보낸다.
    /// </summary>
    public void ShowClassSelect(string server, string name, string password) =>
        Switch(new ClassSelectScreen(this, server, name, password));

    private void Switch(Node screen)
    {
        screen_?.QueueFree();
        screen_ = screen;
        AddChild(screen);
    }

    private void RunTestTimers(double delta)
    {
        elapsed_ += delta;
        if (Options.ShotPath is { } path && !shotTaken_ && elapsed_ >= Options.ShotAfter)
        {
            shotTaken_ = true;
            var error = GetViewport().GetTexture().GetImage().SavePng(path);
            Log(error == Error.Ok ? $"화면 저장: {path}" : $"화면 저장 실패: {error}");
        }

        if (Options.QuitAfter > 0 && elapsed_ >= Options.QuitAfter)
        {
            Options = Options with { QuitAfter = 0 };
            var summary = Summary?.Invoke();
            Log($"요약 {summary ?? "월드 입장 못 함"}");
            GetTree().Quit(summary is null ? 1 : 0);
        }
    }
}
