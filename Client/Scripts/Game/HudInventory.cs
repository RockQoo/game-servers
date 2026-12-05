using GameClient.Net;
using GameClient.Ui;
using Godot;

namespace GameClient.Game;

/// <summary>
/// 오른쪽 아래 가방·우편 아이콘과 두 창(I 가방, M 우편). 아이콘은 polyfork 모델(<c>icon_bag</c>, <c>icon_mail</c>)을 작은 3D 화면에
/// 띄워 천천히 돌린다. 줍기 결과가 오면 캐릭터 화면 위치에서 작은 표식이 가방으로 날아 들어가고, 가방이 통 튄다.
/// 내용은 서버가 보낸 것만 그린다 -- 입장 스냅샷(Z2CPlayerSnapshot)으로 채우고 태스크(Z2CTaskResult)로 고친다.
/// </summary>
public partial class Hud
{
    private const int BagColumns = 5;
    private const int BagSlots = 20;          // 서버 Common::kMaxBagSlots
    private const int SlotSize = 56;
    private const int IconSize = 76;

    private Control root_ = null!;
    private Control bagIcon_ = null!;
    private Label bagGold_ = null!;
    private Control mailIcon_ = null!;
    private Label mailCount_ = null!;
    private Tween? bagBounce_;

    private PanelContainer bagWindow_ = null!;
    private Label bagWindowGold_ = null!;
    private GridContainer bagGrid_ = null!;

    private PanelContainer mailWindow_ = null!;
    private Label mailHeader_ = null!;
    private VBoxContainer mailList_ = null!;
    private Label mailDetail_ = null!;
    private Button mailDelete_ = null!;
    private long selectedMail_;
    private IReadOnlyList<Packets.MailInfo> mails_ = [];
    private int cutAtEnter_;

    public bool BagOpen => bagWindow_.Visible;

    public bool MailOpen => mailWindow_.Visible;

    private void BuildInventory(Control root)
    {
        root_ = root;
        BuildDock(root);
        BuildBagWindow(root);
        BuildMailWindow(root);
    }

    // ---- 아이콘 ----

    private void BuildDock(Control root)
    {
        // 도움말(오른쪽 아래, 한 줄) 바로 위.
        var panel = UiKit.Panel(root, Control.LayoutPreset.BottomRight, new Vector2(-16, -64), Vector2.Zero);
        var row = UiKit.HBox(panel, 14);

        var bag = UiKit.VBox(row, 0);
        bagIcon_ = ModelIcon(bag, "icon_bag", "가방 (I)", ToggleBag);
        bagGold_ = UiKit.Label(bag, "- G", 13, LootView.ColorOf(ItemType.None));
        bagGold_.HorizontalAlignment = HorizontalAlignment.Center;

        var mail = UiKit.VBox(row, 0);
        mailIcon_ = ModelIcon(mail, "icon_mail", "우편함 (M)", ToggleMail);
        mailCount_ = UiKit.Label(mail, "-", 13, UiKit.Info);
        mailCount_.HorizontalAlignment = HorizontalAlignment.Center;
    }

    /// <summary>모델 하나를 따로 떨어진 3D 세계(작은 화면)에 세워 아이콘으로 쓴다. 누르면 <paramref name="onClick"/>.</summary>
    private Control ModelIcon(Control parent, string model, string tooltip, Action onClick)
    {
        var container = new SubViewportContainer
        {
            CustomMinimumSize = new Vector2(IconSize, IconSize),
            Stretch = true,
            TooltipText = tooltip,
            MouseDefaultCursorShape = Control.CursorShape.PointingHand,
            PivotOffset = new Vector2(IconSize / 2f, IconSize / 2f),
        };
        parent.AddChild(container);
        container.GuiInput += @event =>
        {
            if (@event is InputEventMouseButton { Pressed: true, ButtonIndex: MouseButton.Left })
            {
                onClick();
            }
        };

        var viewport = new SubViewport
        {
            OwnWorld3D = true,
            TransparentBg = true,
            Size = new Vector2I(IconSize, IconSize),
            RenderTargetUpdateMode = SubViewport.UpdateMode.Always,
        };
        container.AddChild(viewport);

        var spin = new IconSpin();
        viewport.AddChild(spin);
        spin.AddChild(main_.Models.Create(model, 1f));   // 높이 1로 맞춰 모델마다 크기가 달라도 같은 틀에 들어간다

        viewport.AddChild(new DirectionalLight3D { RotationDegrees = new Vector3(-45, 30, 0), LightEnergy = 1.2f });
        viewport.AddChild(new WorldEnvironment
        {
            Environment = new Godot.Environment
            {
                AmbientLightSource = Godot.Environment.AmbientSource.Color,
                AmbientLightColor = Colors.White,
                AmbientLightEnergy = 0.6f,
            },
        });
        var camera = new Camera3D { Fov = 35, Position = new Vector3(0, 0.7f, 1.7f) };
        viewport.AddChild(camera);
        camera.LookAtFromPosition(camera.Position, new Vector3(0, 0.45f, 0), Vector3.Up);
        return container;
    }

    /// <summary>아이콘 모델을 천천히 돌린다.</summary>
    private sealed partial class IconSpin : Node3D
    {
        public override void _Process(double delta) => RotateY((float)delta * 0.8f);
    }

    /// <summary>
    /// 주운 것이 가방으로 들어가는 연출: 캐릭터 화면 위치(<paramref name="from"/>)에서 작은 표식이 곡선을 그리며 가방 아이콘까지 날아가고,
    /// 닿으면 가방이 통 튄다. 골드는 동그란 동전, 아이템은 그 색의 네모.
    /// </summary>
    public void FlyIntoBag(Vector2 from, ItemType type)
    {
        var gold = type == ItemType.None;
        var size = gold ? 18f : 16f;
        var token = new Panel
        {
            Size = new Vector2(size, size),
            PivotOffset = new Vector2(size / 2, size / 2),
            MouseFilter = Control.MouseFilterEnum.Ignore,
        };
        token.AddThemeStyleboxOverride("panel", new StyleBoxFlat
        {
            BgColor = LootView.ColorOf(type),
            BorderColor = new Color(0, 0, 0, 0.6f),
            BorderWidthLeft = 2, BorderWidthTop = 2, BorderWidthRight = 2, BorderWidthBottom = 2,
            CornerRadiusTopLeft = gold ? 9 : 3, CornerRadiusTopRight = gold ? 9 : 3,
            CornerRadiusBottomLeft = gold ? 9 : 3, CornerRadiusBottomRight = gold ? 9 : 3,
        });
        root_.AddChild(token);

        var start = from - (token.Size / 2);
        var end = bagIcon_.GlobalPosition + (bagIcon_.Size / 2) - (token.Size / 2);
        var lift = new Vector2(0, -Mathf.Max(80f, start.DistanceTo(end) * 0.35f));   // 위로 볼록한 곡선
        token.Position = start;

        var tween = token.CreateTween();
        tween.TweenMethod(Callable.From<float>(t =>
        {
            var u = 1 - t;
            var control = ((start + end) / 2) + lift;
            token.Position = (u * u * start) + (2 * u * t * control) + (t * t * end);   // 2차 베지어
            token.Scale = Vector2.One * Mathf.Lerp(1.3f, 0.7f, t);
        }), 0f, 1f, 0.6).SetEase(Tween.EaseType.In).SetTrans(Tween.TransitionType.Sine);
        tween.TweenCallback(Callable.From(() =>
        {
            token.QueueFree();
            Bounce(bagIcon_);
        }));
    }

    private void Bounce(Control icon)
    {
        bagBounce_?.Kill();
        icon.Scale = Vector2.One * 1.25f;
        bagBounce_ = icon.CreateTween();
        bagBounce_.TweenProperty(icon, "scale", Vector2.One, 0.35).SetEase(Tween.EaseType.Out).SetTrans(Tween.TransitionType.Back);
    }

    // ---- 가방 창 ----

    private void BuildBagWindow(Control root)
    {
        bagWindow_ = UiKit.Panel(root, Control.LayoutPreset.Center, Vector2.Zero, Vector2.Zero);
        bagWindow_.Visible = false;
        var box = UiKit.VBox(bagWindow_, 10);
        var title = UiKit.HBox(box, 12);
        UiKit.Label(title, "가방", 20, UiKit.Accent);
        bagWindowGold_ = UiKit.Label(title, "골드 -", 16, LootView.ColorOf(ItemType.None));
        bagWindowGold_.SizeFlagsHorizontal = Control.SizeFlags.ExpandFill;
        bagWindowGold_.HorizontalAlignment = HorizontalAlignment.Right;

        bagGrid_ = new GridContainer { Columns = BagColumns };
        bagGrid_.AddThemeConstantOverride("h_separation", 6);
        bagGrid_.AddThemeConstantOverride("v_separation", 6);
        box.AddChild(bagGrid_);
        UiKit.Label(box, "칸에 마우스를 올리면 이름이 보입니다  ·  I 또는 Esc로 닫기", 12, UiKit.Muted);
        SetBag([]);
    }

    public void ToggleBag()
    {
        bagWindow_.Visible = !bagWindow_.Visible;
        if (bagWindow_.Visible)
        {
            mailWindow_.Visible = false;
        }
    }

    /// <summary>가방 칸을 다시 그린다. 서버가 아는 묶음(itemId 단위)을 그대로 한 칸씩, 나머지는 빈 칸.</summary>
    public void SetBag(IReadOnlyList<Packets.ItemStack> stacks)
    {
        foreach (var child in bagGrid_.GetChildren())
        {
            child.QueueFree();
        }

        for (var index = 0; index < BagSlots; index++)
        {
            bagGrid_.AddChild(index < stacks.Count ? FilledSlot(stacks[index]) : EmptySlot());
        }
    }

    private static PanelContainer Slot(string tooltip)
    {
        var slot = new PanelContainer { CustomMinimumSize = new Vector2(SlotSize, SlotSize), TooltipText = tooltip };
        slot.AddThemeStyleboxOverride("panel", new StyleBoxFlat
        {
            BgColor = new Color(0, 0, 0, 0.35f),
            BorderColor = new Color(1, 1, 1, 0.15f),
            BorderWidthLeft = 1, BorderWidthTop = 1, BorderWidthRight = 1, BorderWidthBottom = 1,
            CornerRadiusTopLeft = 4, CornerRadiusTopRight = 4, CornerRadiusBottomLeft = 4, CornerRadiusBottomRight = 4,
        });
        return slot;
    }

    private static PanelContainer EmptySlot() => Slot("빈 칸");

    private static PanelContainer FilledSlot(Packets.ItemStack stack)
    {
        var slot = Slot($"{LootView.NameOf(stack.Type)} x{stack.Count}\nitemId {stack.ItemId}");
        var center = new CenterContainer { MouseFilter = Control.MouseFilterEnum.Ignore };
        slot.AddChild(center);
        center.AddChild(new ColorRect
        {
            CustomMinimumSize = new Vector2(26, 26),
            Color = LootView.ColorOf(stack.Type),
            MouseFilter = Control.MouseFilterEnum.Ignore,
        });
        var count = UiKit.Label(slot, $"{stack.Count}", 13);
        count.HorizontalAlignment = HorizontalAlignment.Right;
        count.VerticalAlignment = VerticalAlignment.Bottom;
        count.MouseFilter = Control.MouseFilterEnum.Ignore;
        return slot;
    }

    private void SetDockGold(long gold)
    {
        bagGold_.Text = $"{gold:N0} G";
        bagWindowGold_.Text = $"골드 {gold:N0}";
    }

    // ---- 우편 창 ----

    private void BuildMailWindow(Control root)
    {
        mailWindow_ = UiKit.Panel(root, Control.LayoutPreset.Center, Vector2.Zero, new Vector2(640, 0));
        mailWindow_.Visible = false;
        var box = UiKit.VBox(mailWindow_, 10);
        mailHeader_ = UiKit.Label(box, "우편함", 20, UiKit.Accent);

        var columns = UiKit.HBox(box, 12);
        var scroll = new ScrollContainer { CustomMinimumSize = new Vector2(240, 300), HorizontalScrollMode = ScrollContainer.ScrollMode.Disabled };
        columns.AddChild(scroll);
        mailList_ = UiKit.VBox(scroll, 4);
        mailList_.SizeFlagsHorizontal = Control.SizeFlags.ExpandFill;

        var detail = UiKit.VBox(columns, 8);
        detail.SizeFlagsHorizontal = Control.SizeFlags.ExpandFill;
        mailDetail_ = UiKit.Label(detail, "왼쪽에서 우편을 고르세요.", 14);
        mailDetail_.AutowrapMode = TextServer.AutowrapMode.WordSmart;
        mailDetail_.CustomMinimumSize = new Vector2(360, 0);
        mailDetail_.SizeFlagsVertical = Control.SizeFlags.ExpandFill;
        mailDelete_ = UiKit.Button(detail, "삭제", () => world_.DeleteMail(selectedMail_));
        mailDelete_.Disabled = true;

        UiKit.Label(box, "M 또는 Esc로 닫기", 12, UiKit.Muted);
    }

    public void ToggleMail()
    {
        mailWindow_.Visible = !mailWindow_.Visible;
        if (mailWindow_.Visible)
        {
            bagWindow_.Visible = false;
        }
    }

    public void CloseWindows()
    {
        bagWindow_.Visible = false;
        mailWindow_.Visible = false;
    }

    /// <summary>
    /// 우편 목록을 다시 그린다(최신부터). <paramref name="cutAtEnter"/>는 입장 스냅샷이 프레임에 다 못 실어 빠진 통 수다
    /// -- 서버에는 있지만 이 화면에는 없는 우편이 있다는 표시다.
    /// </summary>
    public void SetMails(IReadOnlyList<Packets.MailInfo> mails, int cutAtEnter)
    {
        mails_ = mails;
        cutAtEnter_ = cutAtEnter;
        mailCount_.Text = $"{mails.Count}통";
        mailHeader_.Text = cutAtEnter > 0
            ? $"우편함  {mails.Count}통  (입장 때 {cutAtEnter}통은 한 번에 못 받음)"
            : $"우편함  {mails.Count}통";

        foreach (var child in mailList_.GetChildren())
        {
            child.QueueFree();
        }

        foreach (var mail in mails)
        {
            var row = UiKit.Button(mailList_, $"{mail.Title}\n{Remaining(mail.EndUt)}", () => SelectMail(mail.MailId));
            row.Alignment = HorizontalAlignment.Left;
            row.ClipText = true;
            row.ToggleMode = true;
            row.ButtonPressed = mail.MailId == selectedMail_;
        }

        if (mails.All(mail => mail.MailId != selectedMail_))
        {
            selectedMail_ = 0;
        }

        ShowSelectedMail();
    }

    private void SelectMail(long mailId)
    {
        selectedMail_ = mailId;
        SetMails(mails_, cutAtEnter_);
    }

    private void ShowSelectedMail()
    {
        var found = mails_.FirstOrDefault(mail => mail.MailId == selectedMail_);
        mailDelete_.Disabled = selectedMail_ == 0;
        if (selectedMail_ == 0)
        {
            mailDetail_.Text = mails_.Count == 0 ? "받은 우편이 없습니다." : "왼쪽에서 우편을 고르세요.";
            return;
        }

        // 서버가 보낸 값을 그대로 보인다 -- 정확히 왔는지 확인하는 화면이다.
        mailDetail_.Text =
            $"우편 ID   {found.MailId}\n" +
            $"제목      {found.Title}\n" +
            $"보낸 시각 {Time(found.SendUt)}  (sendUt {found.SendUt})\n" +
            $"만료 시각 {Time(found.EndUt)}  (endUt {found.EndUt}, {Remaining(found.EndUt)})\n" +
            $"본문 {System.Text.Encoding.UTF8.GetByteCount(found.Body)}바이트\n\n" +
            (found.Body.Length == 0 ? "(본문 없음)" : found.Body);
    }

    private static string Time(long unixSeconds) =>
        DateTimeOffset.FromUnixTimeSeconds(unixSeconds).ToLocalTime().ToString("yyyy-MM-dd HH:mm:ss");

    private static string Remaining(long endUt)
    {
        var left = TimeSpan.FromSeconds(endUt - DateTimeOffset.UtcNow.ToUnixTimeSeconds());
        return left <= TimeSpan.Zero ? "만료됨"
            : left.TotalDays >= 1 ? $"{(int)left.TotalDays}일 남음"
            : left.TotalHours >= 1 ? $"{(int)left.TotalHours}시간 남음"
            : $"{Math.Max(1, (int)left.TotalMinutes)}분 남음";
    }
}
