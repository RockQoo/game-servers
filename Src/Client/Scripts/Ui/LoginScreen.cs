using GameClient.Game;
using GameClient.Net;
using Godot;

namespace GameClient.Ui;

/// <summary>
/// 접속과 로그인. 뒤에서는 캐릭터 8종이 원판 위에서 돈다.
/// 로그인은 Gateway를 지나 World가 처리한다(<c>C2WLogin</c> → <c>W2CLogin</c>). 계정이 없으면 서버가 그 자리에서 만든다 --
/// 처음에는 직업 없이 보내고, 서버가 "새 이름이니 직업을 골라라"(<see cref="ErrorText.ClassRequired"/>)로 답하면 연결을 둔 채
/// 직업 선택 화면(<see cref="ClassSelectScreen"/>)으로 넘어간다. 있는 이름이면 지금처럼 바로 입장한다.
/// 같은 계정의 앞선 접속이 남아 있으면 서버가 그 접속을 끊고 306 으로 답한다 -- 연결을 둔 채 잠시 뒤 같은 연결로 다시 보낸다(<see cref="LoginRetry"/>,
/// 자동 로그인 포함). 상한을 넘으면 지금처럼 실패로 닫는다.
/// </summary>
public partial class LoginScreen : Node, IPacketScreen
{
    private const string ConfigPath = "user://client.cfg";
    private static readonly TimeSpan ConnectTimeout = TimeSpan.FromSeconds(3);
    private const double LoginTimeoutSeconds = 5;

    private readonly Main main_;
    private readonly string initialMessage_;
    private Node3D turntable_ = null!;
    private LineEdit server_ = null!;
    private LineEdit name_ = null!;
    private LineEdit password_ = null!;
    private Button enter_ = null!;
    private Label status_ = null!;
    private bool busy_;
    private double waitingSince_ = -1;
    private double now_;
    private LoginRetry retry_ = new();
    private string loginName_ = "";       // 이 시도에서 보낸 이름·비밀번호(다시 보낼 때 같은 값 -- 입력 칸을 그사이 고쳐도)
    private string loginPassword_ = "";

    public LoginScreen(Main main, string message)
    {
        main_ = main;
        initialMessage_ = message;
    }

    public override void _Ready()
    {
        BuildStage();
        BuildForm();
        if (main_.Options.AutoLogin)
        {
            Callable.From(Login).CallDeferred();
        }
    }

    public override void _Process(double delta)
    {
        now_ += delta;
        turntable_.RotateY((float)delta * 0.35f);
        if (waitingSince_ >= 0 && now_ - waitingSince_ > LoginTimeoutSeconds)
        {
            Fail("로그인 응답이 없습니다. WorldServer가 떠 있는지 확인하세요");
        }

        if (retry_.Due(now_) && main_.Link is { Connected: true } link)
        {
            Main.Log($"로그인 다시 보내기 {retry_.Retries}/{LoginRetry.MaxRetries} name={loginName_}");
            link.Send(PacketId.C2WLogin, Packets.Login(loginName_, loginPassword_));
            waitingSince_ = now_;
        }
    }

    public void OnPacket(InboundPacket packet)
    {
        if (packet.Id != PacketId.W2CLogin)
        {
            return;
        }

        waitingSince_ = -1;
        if (!Packets.TryReadLoginResult(packet.Body, out var errorCode, out var playerId, out var name, out var characterClass, out var level))
        {
            Fail("로그인 응답을 읽지 못했습니다");
            return;
        }

        if (errorCode == ErrorText.ClassRequired)
        {
            // 새 이름. 연결은 그대로 두고(Main.Link) 직업을 고르러 간다.
            Main.Log($"새 이름 -- 직업 선택 name={name_.Text.Trim()}");
            main_.ShowClassSelect(server_.Text.Trim(), name_.Text.Trim(), password_.Text);
            return;
        }

        if (errorCode != 0 && retry_.OnRefused(errorCode, now_))
        {
            // 306: 앞선 접속이 나가는 중. 연결은 그대로 두고 잠시 뒤 다시 보낸다(_Process).
            Main.Log($"로그인 잠시 거절({errorCode}) -- {LoginRetry.DelaySeconds}초 뒤 다시 보냄 name={loginName_}");
            SetStatus($"{ErrorText.Describe(errorCode)} -- 자동으로 다시 시도합니다({retry_.Retries + 1}/{LoginRetry.MaxRetries})", UiKit.Muted);
            return;
        }

        if (errorCode != 0)
        {
            Fail(ErrorText.Describe(errorCode));
            return;
        }

        Main.Log($"로그인 성공 playerId={playerId} name={name} class={characterClass} level={level.Level} exp={level.Exp}");
        SaveLogin(server_.Text.Trim(), name_.Text.Trim());
        main_.ShowWorld(new LoginInfo(playerId, name, characterClass, level));
    }

    /// <summary>다음 실행 때 채워 둘 서버·이름. 직업 선택 화면에서 입장해도 같이 남긴다.</summary>
    public static void SaveLogin(string server, string name)
    {
        var config = new ConfigFile();
        config.SetValue("login", "server", server);
        config.SetValue("login", "name", name);
        config.Save(ConfigPath);
    }

    public void OnLinkClosed(string reason) => Fail(reason);

    private void BuildStage()
    {
        var stage = new Node3D();
        AddChild(stage);
        Scenery.AddSkyAndSun(stage);
        stage.AddChild(new Camera3D { Position = new Vector3(0, 2.6f, 7.5f), RotationDegrees = new Vector3(-12, 0, 0), Fov = 50 });

        stage.AddChild(new MeshInstance3D
        {
            Mesh = new CylinderMesh { TopRadius = 4.2f, BottomRadius = 4.4f, Height = 0.3f, RadialSegments = 64 },
            MaterialOverride = new StandardMaterial3D { AlbedoColor = new Color("#3d4a5c"), Roughness = 0.8f },
            Position = new Vector3(1.6f, -0.15f, 0),
        });

        // 원판 위 캐릭터 전부(직업마다 하나). 오른쪽에 치우쳐 두어 왼쪽 입력 패널과 겹치지 않게 한다.
        turntable_ = new Node3D { Position = new Vector3(1.6f, 0, 0) };
        stage.AddChild(turntable_);
        var count = ModelLibrary.Characters.Length;
        for (var i = 0; i < count; i++)
        {
            var angle = Mathf.Tau * i / count;
            var model = main_.Models.Create(ModelLibrary.Characters[i], 1.8f);
            model.Position = new Vector3(Mathf.Sin(angle) * 1.4f, 0, Mathf.Cos(angle) * 1.4f);
            // 모델 앞쪽은 +X 다(ModelLibrary.Create). Y 로 angle - 90도 돌리면 +X 가 원판 바깥(sin, 0, cos)을 본다.
            model.Rotation = new Vector3(0, angle - Mathf.Pi / 2, 0);
            turntable_.AddChild(model);
            if (ModelLibrary.FindAnimator(model) is { } animator && animator.HasAnimation("idle"))
            {
                animator.GetAnimation("idle").LoopMode = Animation.LoopModeEnum.Linear;
                animator.Play("idle");
            }
        }
    }

    private void BuildForm()
    {
        var root = UiKit.ScreenRoot(this, main_.Theme);
        var panel = UiKit.Panel(root, Control.LayoutPreset.CenterLeft, new Vector2(80, 0), new Vector2(420, 0));
        var box = UiKit.VBox(panel, 10);
        UiKit.Label(box, "game-servers", 30, UiKit.Accent);
        UiKit.Label(box, "Gateway → World → Zone 분산 서버 테스트 클라이언트", 14, UiKit.Muted);

        var config = new ConfigFile();
        config.Load(ConfigPath);
        var savedName = config.GetValue("login", "name", "").AsString();
        var defaultName = main_.Options.Name.Length > 0 ? main_.Options.Name
            : savedName.Length > 0 ? savedName : $"player{Random.Shared.Next(1000, 9999)}";

        UiKit.Label(box, "서버(Gateway)", 13, UiKit.Muted);
        server_ = UiKit.Input(box, "127.0.0.1:9000", config.GetValue("login", "server", main_.Options.Server).AsString());
        UiKit.Label(box, "이름", 13, UiKit.Muted);
        name_ = UiKit.Input(box, "이름", defaultName);
        UiKit.Label(box, "비밀번호", 13, UiKit.Muted);
        password_ = UiKit.Input(box, "비밀번호", main_.Options.Password, secret: true);
        password_.TextSubmitted += _ => Login();
        name_.TextSubmitted += _ => Login();

        enter_ = UiKit.Button(box, "입장", Login);
        status_ = UiKit.Label(box, initialMessage_, 14, UiKit.Danger);
        status_.AutowrapMode = TextServer.AutowrapMode.WordSmart;
        UiKit.Label(box, "처음 쓰는 이름이면 직업을 고른 뒤 서버가 그 자리에서 계정을 만듭니다.", 12, UiKit.Muted);
    }

    private async void Login()
    {
        if (busy_)
        {
            return;
        }

        var address = server_.Text.Trim();
        var colon = address.LastIndexOf(':');
        if (colon <= 0 || !int.TryParse(address[(colon + 1)..], out var port))
        {
            SetStatus("서버 주소는 host:port 모양으로 적습니다", UiKit.Danger);
            return;
        }

        if (name_.Text.Trim().Length == 0 || password_.Text.Length == 0)
        {
            SetStatus("이름과 비밀번호를 적으세요", UiKit.Danger);
            return;
        }

        busy_ = true;
        enter_.Disabled = true;
        SetStatus("Gateway에 접속하는 중...", UiKit.Muted);
        var link = new GameLink();
        var error = await link.ConnectAsync(address[..colon], port, ConnectTimeout);
        if (!IsInsideTree())
        {
            link.Dispose();
            return;
        }

        if (error is not null)
        {
            link.Dispose();
            Fail(error);
            return;
        }

        main_.Attach(link);
        retry_ = new LoginRetry();
        loginName_ = name_.Text.Trim();
        loginPassword_ = password_.Text;
        link.Send(PacketId.C2WLogin, Packets.Login(loginName_, loginPassword_));
        waitingSince_ = now_;
        SetStatus("로그인 확인 중...", UiKit.Muted);
    }

    private void Fail(string message)
    {
        Main.Log($"로그인 실패: {message}");
        waitingSince_ = -1;
        retry_ = new LoginRetry();
        main_.Detach();
        busy_ = false;
        enter_.Disabled = false;
        SetStatus(message, UiKit.Danger);
    }

    private void SetStatus(string text, Color color)
    {
        status_.Text = text;
        UiKit.SetColor(status_, color);
    }
}
