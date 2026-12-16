using GameClient.Game;
using GameClient.Net;
using Godot;

namespace GameClient.Ui;

/// <summary>
/// 처음엔 직업 없이 보낸다: 새 이름이면 서버가 <see cref="ErrorText.ClassRequired"/>로 답하고, 연결을 둔 채 <see cref="ClassSelectScreen"/>으로 간다.
/// 같은 계정의 앞선 접속이 남아 있으면 서버가 그 접속을 끊고 306 으로 답한다: 연결을 둔 채 잠시 뒤 같은 연결로 다시 보낸다(<see cref="LoginRetry"/>).
/// </summary>
public partial class LoginScreen : Node, IPacketScreen
{
    private const string ConfigPath = "user://client.cfg";
    private static readonly TimeSpan s_connectTimeout = TimeSpan.FromSeconds(3);
    private const double LoginTimeoutSeconds = 5;
    private const float TurntableRadPerSec = 0.35f;
    private const float TurntableRadius = 1.4f;
    // 이름 칸이 비어 있을 때 채우는 player#### 의 번호 범위(위쪽은 빼고)
    private const Int32 GuestNumberMin = 1000;
    private const Int32 GuestNumberMaxExclusive = 9999;

    private readonly Main _main;
    private readonly string _initialMessage;
    private Node3D _turntable = null!;
    private LineEdit _server = null!;
    private LineEdit _name = null!;
    private LineEdit _password = null!;
    private Button _enter = null!;
    private Label _status = null!;
    private bool _isBusy;
    private double _waitingSince = -1;
    private double _now;
    private LoginRetry _retry = new();
    // 306 뒤 다시 보낼 때 같은 값을 쓴다(그사이 입력 칸을 고쳐도)
    private string _loginName = "";
    private string _loginPassword = "";

    public LoginScreen(Main main, string message)
    {
        _main = main;
        _initialMessage = message;
    }

    public override void _Ready()
    {
        BuildStage();
        BuildForm();
        if (_main.Options.IsAutoLoginEnabled)
        {
            Callable.From(Login).CallDeferred();
        }
    }

    public override void _Process(double delta)
    {
        _now += delta;
        _turntable.RotateY((float)delta * TurntableRadPerSec);
        if (_waitingSince >= 0 && _now - _waitingSince > LoginTimeoutSeconds)
        {
            Fail("로그인 응답이 없습니다. WorldServer가 떠 있는지 확인하세요");
        }

        if (_retry.TryTakeResend(_now) && _main.Link is { IsConnected: true } link)
        {
            Main.Log($"로그인 다시 보내기 {_retry.Retries}/{LoginRetry.MaxRetries} name={_loginName}");
            link.Send(PacketId.C2WLogin, Packets.Login(_loginName, _loginPassword));
            _waitingSince = _now;
        }
    }

    public void OnPacket(InboundPacket packet)
    {
        if (packet.Id != PacketId.W2CLogin)
        {
            return;
        }

        _waitingSince = -1;
        if (!Packets.TryReadLoginResult(packet.BodyBytes, out var errorCode, out var playerId, out var name,
            out var characterClass, out var level))
        {
            Fail("로그인 응답을 읽지 못했습니다");
            return;
        }

        if (errorCode == ErrorText.ClassRequired)
        {
            Main.Log($"새 이름 -- 직업 선택 name={_name.Text.Trim()}");
            _main.ShowClassSelect(_server.Text.Trim(), _name.Text.Trim(), _password.Text);
            return;
        }

        if (errorCode != 0 && _retry.TryScheduleRetry(errorCode, _now))
        {
            // 306: 앞선 접속이 나가는 중. 잠시 뒤 같은 연결로 다시 보낸다(_Process).
            Main.Log($"로그인 잠시 거절({errorCode}) -- {LoginRetry.DelaySeconds}초 뒤 다시 보냄 name={_loginName}");
            SetStatus($"{ErrorText.Describe(errorCode)} -- 자동으로 다시 시도합니다({_retry.Retries + 1}/{LoginRetry.MaxRetries})",
                UiKit.Muted);
            return;
        }

        if (errorCode != 0)
        {
            Fail(ErrorText.Describe(errorCode));
            return;
        }

        Main.Log($"로그인 성공 playerId={playerId} name={name} class={characterClass} level={level.Level} exp={level.Exp}");
        SaveLogin(_server.Text.Trim(), _name.Text.Trim());
        _main.ShowWorld(new LoginInfo(playerId, name, characterClass, level));
    }

    /// <summary>다음 실행 때 채워 둘 서버·이름. 직업 선택 화면에서 입장할 때도 부른다.</summary>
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
        stage.AddChild(new Camera3D
        {
            Position = UiKit.StageCameraPosition,
            RotationDegrees = UiKit.StageCameraRotationDegrees,
            Fov = UiKit.StageCameraFov
        });

        stage.AddChild(new MeshInstance3D
        {
            Mesh = new CylinderMesh
            {
                TopRadius = UiKit.PedestalTopRadius,
                BottomRadius = UiKit.PedestalBottomRadius,
                Height = UiKit.PedestalHeight,
                RadialSegments = UiKit.PedestalRadialSegments,
            },
            MaterialOverride =
                new StandardMaterial3D { AlbedoColor = new Color("#3d4a5c"), Roughness = UiKit.PedestalRoughness },
            Position = UiKit.PedestalPosition,
        });

        // 오른쪽에 치우쳐 두어 왼쪽 입력 패널과 겹치지 않게 한다.
        _turntable = new Node3D { Position = new Vector3(UiKit.StageCenterX, 0, 0) };
        stage.AddChild(_turntable);
        var count = ModelLibrary.Characters.Length;
        for (var i = 0; i < count; i++)
        {
            var angle = Mathf.Tau * i / count;
            var model = _main.Models.Create(ModelLibrary.Characters[i], 1.8f);
            model.Position = new Vector3(Mathf.Sin(angle) * TurntableRadius, 0, Mathf.Cos(angle) * TurntableRadius);
            // 모델 앞쪽은 +X 다(ModelLibrary.Create). angle - 90도 돌리면 원판 바깥을 본다.
            model.Rotation = new Vector3(0, angle - Mathf.Pi / 2, 0);
            _turntable.AddChild(model);
            if (ModelLibrary.FindAnimator(model) is { } animator && animator.HasAnimation("idle"))
            {
                animator.GetAnimation("idle").LoopMode = Animation.LoopModeEnum.Linear;
                animator.Play("idle");
            }
        }
    }

    private void BuildForm()
    {
        var root = UiKit.ScreenRoot(this, _main.Theme);
        var panel = UiKit.Panel(root, Control.LayoutPreset.CenterLeft, UiKit.FormPanelOffset, UiKit.FormPanelMinSize);
        var box = UiKit.VBox(panel, UiKit.FormSeparation);
        UiKit.Label(box, "game-servers", UiKit.TitleFontSize, UiKit.Accent);
        UiKit.Label(box, "Gateway → World → Zone 분산 서버 테스트 클라이언트", UiKit.TextFontSize, UiKit.Muted);

        var config = new ConfigFile();
        config.Load(ConfigPath);
        var savedName = config.GetValue("login", "name", "").AsString();
        var defaultName = _main.Options.Name.Length > 0 ? _main.Options.Name
            : savedName.Length > 0 ? savedName : $"player{Random.Shared.Next(GuestNumberMin, GuestNumberMaxExclusive)}";

        UiKit.Label(box, "서버(Gateway)", UiKit.SmallFontSize, UiKit.Muted);
        _server =
            UiKit.Input(box, "127.0.0.1:9000", config.GetValue("login", "server", _main.Options.Server).AsString());
        UiKit.Label(box, "이름", UiKit.SmallFontSize, UiKit.Muted);
        _name = UiKit.Input(box, "이름", defaultName);
        UiKit.Label(box, "비밀번호", UiKit.SmallFontSize, UiKit.Muted);
        _password = UiKit.Input(box, "비밀번호", _main.Options.Password, isSecret: true);
        _password.TextSubmitted += _ => Login();
        _name.TextSubmitted += _ => Login();

        _enter = UiKit.Button(box, "입장", Login);
        _status = UiKit.Label(box, _initialMessage, UiKit.TextFontSize, UiKit.Danger);
        _status.AutowrapMode = TextServer.AutowrapMode.WordSmart;
        UiKit.Label(box, "처음 쓰는 이름이면 직업을 고른 뒤 서버가 그 자리에서 계정을 만듭니다.", UiKit.HintFontSize, UiKit.Muted);
    }

    private async void Login()
    {
        if (_isBusy)
        {
            return;
        }

        var address = _server.Text.Trim();
        var colon = address.LastIndexOf(':');
        if (colon <= 0 || !Int32.TryParse(address[(colon + 1)..], out var port))
        {
            SetStatus("서버 주소는 host:port 모양으로 적습니다", UiKit.Danger);
            return;
        }

        if (_name.Text.Trim().Length == 0 || _password.Text.Length == 0)
        {
            SetStatus("이름과 비밀번호를 적으세요", UiKit.Danger);
            return;
        }

        _isBusy = true;
        _enter.Disabled = true;
        SetStatus("Gateway에 접속하는 중...", UiKit.Muted);
        var link = new GameLink();
        var error = await link.ConnectAsync(address[..colon], port, s_connectTimeout);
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

        _main.Attach(link);
        _retry = new LoginRetry();
        _loginName = _name.Text.Trim();
        _loginPassword = _password.Text;
        link.Send(PacketId.C2WLogin, Packets.Login(_loginName, _loginPassword));
        _waitingSince = _now;
        SetStatus("로그인 확인 중...", UiKit.Muted);
    }

    private void Fail(string message)
    {
        Main.Log($"로그인 실패: {message}");
        _waitingSince = -1;
        _retry = new LoginRetry();
        _main.Detach();
        _isBusy = false;
        _enter.Disabled = false;
        SetStatus(message, UiKit.Danger);
    }

    private void SetStatus(string text, Color color)
    {
        _status.Text = text;
        UiKit.SetColor(_status, color);
    }
}
