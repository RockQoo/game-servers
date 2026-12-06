using GameClient.Game;
using GameClient.Net;
using Godot;

namespace GameClient.Ui;

/// <summary>
/// 직업 선택. 로그인에서 서버가 "새 이름이니 직업을 골라라"(<see cref="ErrorText.ClassRequired"/>)로 답했을 때만 뜬다.
/// 연결(<c>Main.Link</c>)은 로그인 화면이 연 것을 그대로 쓰고, 고르면 같은 이름·비밀번호에 직업을 붙여 <c>C2WLogin</c>을 다시 보낸다 --
/// 서버가 그 직업으로 계정을 만들고 바로 입장시킨다. 직업 목록과 수치는 서버와 같은 <c>Shared/Data/classes.csv</c>에서 읽는다.
/// 그림은 그리지 않는다: 뒤의 캐릭터는 직업 모델(classes.csv 의 model), 앞은 기본 UI 컨트롤과 글자뿐이다.
/// </summary>
public partial class ClassSelectScreen : Node, IPacketScreen
{
    private const double LoginTimeoutSeconds = 5;
    private const double AutoPickDelaySeconds = 0.5;   // 자동 로그인일 때 화면이 한 번 그려진 뒤 고른다

    private readonly Main main_;
    private readonly string server_;
    private readonly string name_;
    private readonly string password_;
    private readonly List<Button> buttons_ = [];
    private Label status_ = null!;
    private Node3D stage_ = null!;
    private double waitingSince_ = -1;
    private double now_;
    private bool busy_;

    public ClassSelectScreen(Main main, string server, string name, string password)
    {
        main_ = main;
        server_ = server;
        name_ = name;
        password_ = password;
    }

    private static IReadOnlyList<ClassSpec> Classes => GameData.Instance.GetAll<ClassSpec>().OrderBy(spec => spec.Id).ToList();

    public override void _Ready()
    {
        BuildStage();
        BuildForm();
        Main.Log($"직업 선택 화면 name={name_} classes={string.Join(",", Classes.Select(spec => spec.Key))}");

        // 자동 로그인(--auto)은 --class 의 직업을 고른다. --class=ask 면 사람이 고를 때까지(스크린샷용) 기다린다.
        if (main_.Options.AutoLogin && Classes.FirstOrDefault(spec => spec.Key == main_.Options.Class) is { Name.Length: > 0 } auto)
        {
            GetTree().CreateTimer(AutoPickDelaySeconds).Timeout += () => Choose(auto);
        }
    }

    public override void _Process(double delta)
    {
        now_ += delta;
        if (waitingSince_ >= 0 && now_ - waitingSince_ > LoginTimeoutSeconds)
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

        waitingSince_ = -1;
        if (!Packets.TryReadLoginResult(packet.Body, out var errorCode, out var playerId, out var name, out var characterClass, out var level))
        {
            Fail("로그인 응답을 읽지 못했습니다");
            return;
        }

        if (errorCode != 0)
        {
            // 고르는 사이 남이 같은 이름을 먼저 만들면 비밀번호가 달라 301 이 올 수 있다. 연결은 닫고 로그인 화면으로 돌아간다.
            main_.ShowLogin(ErrorText.Describe(errorCode));
            return;
        }

        Main.Log($"로그인 성공 playerId={playerId} name={name} class={characterClass} level={level.Level} exp={level.Exp} (새 캐릭터)");
        LoginScreen.SaveLogin(server_, name_);
        main_.ShowWorld(new LoginInfo(playerId, name, characterClass, level));
    }

    public void OnLinkClosed(string reason) => main_.ShowLogin(reason);

    private void Choose(ClassSpec spec)
    {
        if (busy_ || main_.Link is not { Connected: true } link)
        {
            if (main_.Link is not { Connected: true })
            {
                main_.ShowLogin("연결이 끊겼습니다. 다시 로그인하세요");
            }

            return;
        }

        busy_ = true;
        foreach (var button in buttons_)
        {
            button.Disabled = true;
        }

        Main.Log($"직업 선택 {spec.Key}");
        link.Send(PacketId.C2WLogin, Packets.Login(name_, password_, spec.Id));
        waitingSince_ = now_;
        SetStatus($"{spec.Name}(으)로 캐릭터를 만드는 중...", UiKit.Muted);
    }

    private void Fail(string message)
    {
        Main.Log($"직업 선택 뒤 로그인 실패: {message}");
        main_.ShowLogin(message);
    }

    private void SetStatus(string text, Color color)
    {
        status_.Text = text;
        UiKit.SetColor(status_, color);
    }

    // 뒤: 로그인 화면과 같은 하늘·원판 위에 직업 모델을 나란히 세운다(왼쪽부터 classes.csv id 순서).
    private void BuildStage()
    {
        stage_ = new Node3D();
        AddChild(stage_);
        Scenery.AddSkyAndSun(stage_);
        stage_.AddChild(new Camera3D { Position = new Vector3(0, 2.6f, 7.5f), RotationDegrees = new Vector3(-12, 0, 0), Fov = 50 });
        stage_.AddChild(new MeshInstance3D
        {
            Mesh = new CylinderMesh { TopRadius = 4.2f, BottomRadius = 4.4f, Height = 0.3f, RadialSegments = 64 },
            MaterialOverride = new StandardMaterial3D { AlbedoColor = new Color("#3d4a5c"), Roughness = 0.8f },
            Position = new Vector3(1.6f, -0.15f, 0),
        });

        var classes = Classes;
        for (var i = 0; i < classes.Count; i++)
        {
            var spec = classes[i];
            var x = 1.6f + ((i - ((classes.Count - 1) / 2f)) * 2.2f);
            var model = main_.Models.Create(spec.Model, 1.8f);
            model.Position = new Vector3(x, 0, 0.6f);
            model.Rotation = new Vector3(0, -Mathf.Pi / 2, 0);   // 모델 앞쪽(+X)이 카메라(+Z)를 본다
            stage_.AddChild(model);
            if (ModelLibrary.FindAnimator(model) is { } animator && animator.HasAnimation("idle"))
            {
                animator.GetAnimation("idle").LoopMode = Animation.LoopModeEnum.Linear;
                animator.Play("idle");
            }

            stage_.AddChild(UiKit.Nameplate(spec.Name, new Vector3(x, 2.3f, 0.6f), UiKit.Accent));
        }
    }

    // 앞: 로그인 화면과 같은 자리·크기의 패널에 직업마다 버튼 하나와 수치 한 줄.
    private void BuildForm()
    {
        var root = UiKit.ScreenRoot(this, main_.Theme);
        var panel = UiKit.Panel(root, Control.LayoutPreset.CenterLeft, new Vector2(80, 0), new Vector2(420, 0));
        var box = UiKit.VBox(panel, 10);
        UiKit.Label(box, "직업 선택", 30, UiKit.Accent);
        var intro = UiKit.Label(box, $"'{name_}'은(는) 처음 쓰는 이름입니다. 직업을 고르면 그 직업으로 캐릭터를 만들고 바로 입장합니다.", 14, UiKit.Muted);
        intro.AutowrapMode = TextServer.AutowrapMode.WordSmart;

        foreach (var spec in Classes)
        {
            buttons_.Add(UiKit.Button(box, spec.Name, () => Choose(spec)));
            var stats = UiKit.Label(box,
                $"HP {spec.MaxHp} · 이동 {spec.MoveSpeed:0.#} · " + string.Join(" · ", spec.Skills.Select((skill, index) => $"{index + 1} {skill.Describe()}")),
                13, UiKit.Muted);
            stats.AutowrapMode = TextServer.AutowrapMode.WordSmart;
        }

        UiKit.Button(box, "뒤로", () => main_.ShowLogin(string.Empty));
        status_ = UiKit.Label(box, string.Empty, 14, UiKit.Danger);
        status_.AutowrapMode = TextServer.AutowrapMode.WordSmart;
        UiKit.Label(box, "직업은 만든 뒤 바꿀 수 없습니다.", 12, UiKit.Muted);
    }
}
