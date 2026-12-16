using GameClient.Game;
using GameClient.Net;
using Godot;

namespace GameClient.Ui;

/// <summary>
/// 서버가 <see cref="ErrorText.ClassRequired"/>로 답했을 때만 뜬다. 로그인 화면이 연 연결(<c>Main.Link</c>)을 그대로 쓰고,
/// 고르면 같은 이름·비밀번호에 직업을 붙여 <c>C2WLogin</c>을 다시 보낸다(서버가 그 직업으로 계정을 만들고 바로 입장시킨다).
/// </summary>
public partial class ClassSelectScreen : Node, IPacketScreen
{
    private const double LoginTimeoutSeconds = 5;
    // 자동 로그인일 때 화면이 한 번 그려진 뒤 고른다
    private const double AutoPickDelaySeconds = 0.5;
    // 직업 모델을 원판 위에 가로로 늘어세운다
    private const float ModelSpacing = 2.2f;
    private const float ModelRowZ = 0.6f;
    private const float NameplateHeight = 2.3f;

    private readonly Main _main;
    private readonly string _server;
    private readonly string _name;
    private readonly string _password;
    private readonly List<Button> _buttons = [];
    private Label _status = null!;
    private Node3D _stage = null!;
    private double _waitingSince = -1;
    private double _now;
    private bool _isBusy;

    public ClassSelectScreen(Main main, string server, string name, string password)
    {
        _main = main;
        _server = server;
        _name = name;
        _password = password;
    }

    private static IReadOnlyList<ClassSpec> Classes =>
        GameData.Instance.GetAll<ClassSpec>().OrderBy(spec => spec.Id).ToList();

    public override void _Ready()
    {
        BuildStage();
        BuildForm();
        Main.Log($"직업 선택 화면 name={_name} classes={string.Join(",", Classes.Select(spec => spec.Key))}");

        // --auto 는 --class 의 직업을 고른다. --class=ask 면 사람이 고를 때까지 기다린다(스크린샷용).
        if (_main.Options.IsAutoLoginEnabled
            && Classes.FirstOrDefault(spec => spec.Key == _main.Options.Class) is { Name.Length: > 0 } auto)
        {
            GetTree().CreateTimer(AutoPickDelaySeconds).Timeout += () => Choose(auto);
        }
    }

    public override void _Process(double delta)
    {
        _now += delta;
        if (_waitingSince >= 0 && _now - _waitingSince > LoginTimeoutSeconds)
        {
            Fail("로그인 응답이 없습니다. WorldServer가 떠 있는지 확인하세요");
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

        if (errorCode != 0)
        {
            // 고르는 사이 남이 같은 이름을 먼저 만들면 비밀번호가 달라 301 이 올 수 있다.
            _main.ShowLogin(ErrorText.Describe(errorCode));
            return;
        }

        Main.Log(
            $"로그인 성공 playerId={playerId} name={name} class={characterClass} level={level.Level} exp={level.Exp} (새 " +
            $"캐릭터)");
        LoginScreen.SaveLogin(_server, _name);
        _main.ShowWorld(new LoginInfo(playerId, name, characterClass, level));
    }

    public void OnLinkClosed(string reason) => _main.ShowLogin(reason);

    private void Choose(ClassSpec spec)
    {
        if (_isBusy || _main.Link is not { IsConnected: true } link)
        {
            if (_main.Link is not { IsConnected: true })
            {
                _main.ShowLogin("연결이 끊겼습니다. 다시 로그인하세요");
            }

            return;
        }

        _isBusy = true;
        foreach (var button in _buttons)
        {
            button.Disabled = true;
        }

        Main.Log($"직업 선택 {spec.Key}");
        link.Send(PacketId.C2WLogin, Packets.Login(_name, _password, spec.Id));
        _waitingSince = _now;
        SetStatus($"{spec.Name}(으)로 캐릭터를 만드는 중...", UiKit.Muted);
    }

    private void Fail(string message)
    {
        Main.Log($"직업 선택 뒤 로그인 실패: {message}");
        _main.ShowLogin(message);
    }

    private void SetStatus(string text, Color color)
    {
        _status.Text = text;
        UiKit.SetColor(_status, color);
    }

    private void BuildStage()
    {
        _stage = new Node3D();
        AddChild(_stage);
        Scenery.AddSkyAndSun(_stage);
        _stage.AddChild(new Camera3D
        {
            Position = UiKit.StageCameraPosition,
            RotationDegrees = UiKit.StageCameraRotationDegrees,
            Fov = UiKit.StageCameraFov
        });
        _stage.AddChild(new MeshInstance3D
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

        var classes = Classes;
        for (var i = 0; i < classes.Count; i++)
        {
            var spec = classes[i];
            var x = UiKit.StageCenterX + ((i - ((classes.Count - 1) / 2f)) * ModelSpacing);
            var model = _main.Models.Create(spec.Model, 1.8f);
            model.Position = new Vector3(x, 0, ModelRowZ);
            // 모델 앞쪽(+X)이 카메라(+Z)를 본다
            model.Rotation = new Vector3(0, -Mathf.Pi / 2, 0);
            _stage.AddChild(model);
            if (ModelLibrary.FindAnimator(model) is { } animator && animator.HasAnimation("idle"))
            {
                animator.GetAnimation("idle").LoopMode = Animation.LoopModeEnum.Linear;
                animator.Play("idle");
            }

            _stage.AddChild(UiKit.Nameplate(spec.Name, new Vector3(x, NameplateHeight, ModelRowZ), UiKit.Accent));
        }
    }

    private void BuildForm()
    {
        var root = UiKit.ScreenRoot(this, _main.Theme);
        var panel = UiKit.Panel(root, Control.LayoutPreset.CenterLeft, UiKit.FormPanelOffset, UiKit.FormPanelMinSize);
        var box = UiKit.VBox(panel, UiKit.FormSeparation);
        UiKit.Label(box, "직업 선택", UiKit.TitleFontSize, UiKit.Accent);
        var intro = UiKit.Label(box, $"'{_name}'은(는) 처음 쓰는 이름입니다. 직업을 고르면 그 직업으로 캐릭터를 만들고 바로 입장합니다.",
            UiKit.TextFontSize, UiKit.Muted);
        intro.AutowrapMode = TextServer.AutowrapMode.WordSmart;

        foreach (var spec in Classes)
        {
            _buttons.Add(UiKit.Button(box, spec.Name, () => Choose(spec)));
            var stats = UiKit.Label(box,
                $"HP {spec.MaxHp} · 이동 {spec.MoveSpeed:0.#} · 좌클릭 "
                + string.Join(" → ", spec.BasicSkills.Select(skill => skill.Describe()))
                + $" · 퀵슬롯 기술 {spec.QuickSkills.Count}개",
                UiKit.SmallFontSize, UiKit.Muted);
            stats.AutowrapMode = TextServer.AutowrapMode.WordSmart;
        }

        UiKit.Button(box, "뒤로", () => _main.ShowLogin(string.Empty));
        _status = UiKit.Label(box, string.Empty, UiKit.TextFontSize, UiKit.Danger);
        _status.AutowrapMode = TextServer.AutowrapMode.WordSmart;
        UiKit.Label(box, "직업은 만든 뒤 바꿀 수 없습니다.", UiKit.HintFontSize, UiKit.Muted);
    }
}
