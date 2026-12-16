using GameClient.Net;
using GameClient.Ui;
using Godot;

namespace GameClient.Game;

/// <summary>내용은 서버가 보낸 것만 그린다: 입장 스냅샷(Z2CPlayerSnapshot)으로 채우고 태스크(Z2CTaskResult)로 고친다.</summary>
public partial class Hud
{
    private const Int32 BagColumns = 5;
    private const Int32 SlotSize = 56;
    private const Int32 IconSize = 76;

    // 아래 오른쪽 도움말 패널 위에 놓는다
    private const Int32 DockBottomOffset = 64;
    // 아이콘 장면: 모델을 3/4 모습으로 세우고 위에서 비춘다
    private static readonly Vector3 s_iconPoseDegrees = new(0, -65, 0);
    private static readonly Vector3 s_iconSunDegrees = new(-45, 30, 0);
    private const float IconSunEnergy = 1.2f;
    private const float IconAmbientEnergy = 0.6f;
    private const Int32 IconCameraFov = 35;
    private static readonly Vector3 s_iconCameraPosition = new(0, 0.7f, 1.7f);
    private static readonly Vector3 s_iconLookAt = new(0, 0.45f, 0);

    // 가방으로 날아가는 토큰(골드는 동그랗게)
    private const float GoldTokenSize = 18f;
    private const float ItemTokenSize = 16f;
    private const Int32 GoldTokenCorner = 9;
    private const Int32 ItemTokenCorner = 3;
    private static readonly Color s_tokenBorder = new(0, 0, 0, 0.6f);
    private const float MinFlyLift = 80f;
    private const float FlyLiftRatio = 0.35f;
    private const float TokenStartScale = 1.3f;
    private const float TokenEndScale = 0.7f;
    private const double TokenFlySeconds = 0.6;
    private const float BounceScale = 1.25f;
    private const double BounceSeconds = 0.35;

    private const Int32 BagGridSeparation = 6;
    private static readonly Color s_slotBackground = new(0, 0, 0, 0.35f);
    private static readonly Color s_slotBorder = new(1, 1, 1, 0.15f);
    private const Int32 SlotCornerRadius = 4;
    private const Int32 SlotSwatchSize = 26;

    private const Int32 MailWindowWidth = 640;
    private const Int32 MailListWidth = 240;
    private const Int32 MailListHeight = 300;
    private const Int32 MailListSeparation = 4;
    private const Int32 MailDetailWidth = 360;

    private Control _root = null!;
    private Control _bagIcon = null!;
    private Label _bagGold = null!;
    private Control _mailIcon = null!;
    private Label _mailCount = null!;
    private Tween? _bagBounce;

    private PanelContainer _bagWindow = null!;
    private Label _bagWindowGold = null!;
    private GridContainer _bagGrid = null!;

    private PanelContainer _mailWindow = null!;
    private Label _mailHeader = null!;
    private VBoxContainer _mailList = null!;
    private Label _mailDetail = null!;
    private Button _mailDelete = null!;
    private Int64 _selectedMail;
    private IReadOnlyList<Packets.MailInfo> _mails = [];
    private Int32 _cutAtEnter;

    public bool IsBagOpen => _bagWindow.Visible;

    public bool IsMailOpen => _mailWindow.Visible;

    private void BuildInventory(Control root)
    {
        _root = root;
        BuildDock(root);
        BuildBagWindow(root);
        BuildMailWindow(root);
    }

    // ---- 아이콘 ----

    private void BuildDock(Control root)
    {
        var panel = UiKit.Panel(root, Control.LayoutPreset.BottomRight, new Vector2(-ScreenMargin, -DockBottomOffset),
            Vector2.Zero);
        var row = UiKit.HBox(panel, 14);

        var bag = UiKit.VBox(row, 0);
        _bagIcon = ModelIcon(bag, "icon_bag", "가방 (I)", ToggleBag);
        _bagGold = UiKit.Label(bag, "- G", UiKit.SmallFontSize, LootView.ColorOf(LootView.Gold));
        _bagGold.HorizontalAlignment = HorizontalAlignment.Center;

        var mail = UiKit.VBox(row, 0);
        _mailIcon = ModelIcon(mail, "icon_mail", "우편함 (M)", ToggleMail);
        _mailCount = UiKit.Label(mail, "-", UiKit.SmallFontSize, UiKit.Info);
        _mailCount.HorizontalAlignment = HorizontalAlignment.Center;
    }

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
            // 움직이지 않으므로 한 번만 그린다
            RenderTargetUpdateMode = SubViewport.UpdateMode.Once,
        };
        container.AddChild(viewport);

        // Create 는 얼굴을 +X(게임 앞)로 돌려 두므로 카메라(+Z) 쪽으로 되돌리고 조금 더 틀어 3/4 모습으로 세운다.
        var pose = new Node3D { RotationDegrees = s_iconPoseDegrees };
        viewport.AddChild(pose);
        pose.AddChild(_main.Models.Create(model, 1f));

        viewport.AddChild(new DirectionalLight3D { RotationDegrees = s_iconSunDegrees, LightEnergy = IconSunEnergy });
        viewport.AddChild(new WorldEnvironment
        {
            Environment = new Godot.Environment
            {
                AmbientLightSource = Godot.Environment.AmbientSource.Color,
                AmbientLightColor = Colors.White,
                AmbientLightEnergy = IconAmbientEnergy,
            },
        });
        var camera = new Camera3D { Fov = IconCameraFov, Position = s_iconCameraPosition };
        viewport.AddChild(camera);
        camera.LookAtFromPosition(camera.Position, s_iconLookAt, Vector3.Up);
        return container;
    }

    /// <param name="from">캐릭터의 화면 위치.</param>
    public void FlyIntoBag(Vector2 from, UInt16 type)
    {
        var isGold = type == LootView.Gold;
        var size = isGold ? GoldTokenSize : ItemTokenSize;
        var token = new Panel
        {
            Size = new Vector2(size, size),
            PivotOffset = new Vector2(size / 2, size / 2),
            MouseFilter = Control.MouseFilterEnum.Ignore,
        };
        token.AddThemeStyleboxOverride("panel", new StyleBoxFlat
        {
            BgColor = LootView.ColorOf(type),
            BorderColor = s_tokenBorder,
            BorderWidthLeft = 2,
            BorderWidthTop = 2,
            BorderWidthRight = 2,
            BorderWidthBottom = 2,
            CornerRadiusTopLeft = isGold ? GoldTokenCorner : ItemTokenCorner,
            CornerRadiusTopRight = isGold ? GoldTokenCorner : ItemTokenCorner,
            CornerRadiusBottomLeft = isGold ? GoldTokenCorner : ItemTokenCorner,
            CornerRadiusBottomRight = isGold ? GoldTokenCorner : ItemTokenCorner,
        });
        _root.AddChild(token);

        var start = from - (token.Size / 2);
        var end = _bagIcon.GlobalPosition + (_bagIcon.Size / 2) - (token.Size / 2);
        // 위로 볼록한 곡선
        var lift = new Vector2(0, -Mathf.Max(MinFlyLift, start.DistanceTo(end) * FlyLiftRatio));
        token.Position = start;

        var tween = token.CreateTween();
        tween.TweenMethod(Callable.From<float>(t =>
        {
            var u = 1 - t;
            var control = ((start + end) / 2) + lift;
            // 2차 베지어
            token.Position = (u * u * start) + (2 * u * t * control) + (t * t * end);
            token.Scale = Vector2.One * Mathf.Lerp(TokenStartScale, TokenEndScale, t);
        }), 0f, 1f, TokenFlySeconds).SetEase(Tween.EaseType.In).SetTrans(Tween.TransitionType.Sine);
        tween.TweenCallback(Callable.From(() =>
        {
            token.QueueFree();
            Bounce(_bagIcon);
        }));
    }

    private void Bounce(Control icon)
    {
        _bagBounce?.Kill();
        icon.Scale = Vector2.One * BounceScale;
        _bagBounce = icon.CreateTween();
        _bagBounce.TweenProperty(icon, "scale", Vector2.One, BounceSeconds).SetEase(Tween.EaseType.Out)
            .SetTrans(Tween.TransitionType.Back);
    }

    // ---- 가방 창 ----

    private void BuildBagWindow(Control root)
    {
        _bagWindow = UiKit.Panel(root, Control.LayoutPreset.Center, Vector2.Zero, Vector2.Zero);
        _bagWindow.Visible = false;
        var box = UiKit.VBox(_bagWindow, 10);
        var title = UiKit.HBox(box, 12);
        UiKit.Label(title, "가방", WindowTitleFontSize, UiKit.Accent);
        _bagWindowGold = UiKit.Label(title, "골드 -", SubtitleFontSize, LootView.ColorOf(LootView.Gold));
        _bagWindowGold.SizeFlagsHorizontal = Control.SizeFlags.ExpandFill;
        _bagWindowGold.HorizontalAlignment = HorizontalAlignment.Right;

        _bagGrid = new GridContainer { Columns = BagColumns };
        _bagGrid.AddThemeConstantOverride("h_separation", BagGridSeparation);
        _bagGrid.AddThemeConstantOverride("v_separation", BagGridSeparation);
        box.AddChild(_bagGrid);
        UiKit.Label(box, "칸에 마우스를 올리면 이름이 보입니다  ·  물약 칸을 누르면 먹습니다(퀵슬롯으로 끌어 놓기)  ·  I 또는 Esc로 닫기",
            UiKit.HintFontSize, UiKit.Muted);
        SetBag([]);
    }

    public void ToggleBag()
    {
        _bagWindow.Visible = !_bagWindow.Visible;
        if (_bagWindow.Visible)
        {
            _mailWindow.Visible = false;
            _skillWindow.Visible = false;
        }
    }

    /// <summary>서버의 묶음(itemId 단위)을 그대로 한 칸씩 그린다.</summary>
    public void SetBag(IReadOnlyList<Packets.ItemStack> stacks)
    {
        foreach (var child in _bagGrid.GetChildren())
        {
            child.QueueFree();
        }

        for (var index = 0; index < ContentLimit.MaxBagSlots; index++)
        {
            _bagGrid.AddChild(index < stacks.Count ? FilledSlot(stacks[index]) : EmptySlot());
        }
    }

    private static PanelContainer Slot(string tooltip)
    {
        var slot = new PanelContainer { CustomMinimumSize = new Vector2(SlotSize, SlotSize), TooltipText = tooltip };
        slot.AddThemeStyleboxOverride("panel", new StyleBoxFlat
        {
            BgColor = s_slotBackground,
            BorderColor = s_slotBorder,
            BorderWidthLeft = 1,
            BorderWidthTop = 1,
            BorderWidthRight = 1,
            BorderWidthBottom = 1,
            CornerRadiusTopLeft = SlotCornerRadius,
            CornerRadiusTopRight = SlotCornerRadius,
            CornerRadiusBottomLeft = SlotCornerRadius,
            CornerRadiusBottomRight = SlotCornerRadius,
        });
        return slot;
    }

    private static PanelContainer EmptySlot() => Slot("빈 칸");

    private PanelContainer FilledSlot(Packets.ItemStack stack)
    {
        var isPotion = GameData.Instance.ItemTable.Find(stack.TemplateId) is { } item && Shop.IsPotion(item);
        var slot = Slot(
            $"{DescribeItem(stack.TemplateId)}\n{stack.Count}개 · itemId " +
            $"{stack.ItemId}{(isPotion ? "\n눌러서 먹기 · 끌어서 퀵슬롯에 놓기" : string.Empty)}");
        ShowTipOnRightClick(slot);
        if (isPotion)
        {
            slot.MouseDefaultCursorShape = Control.CursorShape.PointingHand;
            // 뗄 때 먹는다: 누르는 순간 먹으면 퀵슬롯으로 끌 수 없다(끌기를 마친 뗌은 이 칸에 오지 않는다).
            slot.GuiInput += @event =>
            {
                if (@event is InputEventMouseButton { Pressed: false, ButtonIndex: MouseButton.Left })
                {
                    _world.UseItem(stack.ItemId);
                }
            };
            var data = QuickSlot.Item(stack.TemplateId).Encode();
            slot.SetDragForwarding(Callable.From((Vector2 _) => DragOut(slot, LootView.NameOf(stack.TemplateId), data)),
                Callable.From((Vector2 _, Variant _) => false), Callable.From((Vector2 _, Variant _) => { }));
        }

        var center = new CenterContainer { MouseFilter = Control.MouseFilterEnum.Ignore };
        slot.AddChild(center);
        center.AddChild(new ColorRect
        {
            CustomMinimumSize = new Vector2(SlotSwatchSize, SlotSwatchSize),
            Color = LootView.ColorOf(stack.TemplateId),
            MouseFilter = Control.MouseFilterEnum.Ignore,
        });
        var count = UiKit.Label(slot, $"{stack.Count}", UiKit.SmallFontSize);
        count.HorizontalAlignment = HorizontalAlignment.Right;
        count.VerticalAlignment = VerticalAlignment.Bottom;
        count.MouseFilter = Control.MouseFilterEnum.Ignore;
        return slot;
    }

    private void SetDockGold(Int64 gold)
    {
        _bagGold.Text = $"{gold:N0} G";
        _bagWindowGold.Text = $"골드 {gold:N0}";
    }

    // ---- 우편 창 ----

    private void BuildMailWindow(Control root)
    {
        _mailWindow = UiKit.Panel(root, Control.LayoutPreset.Center, Vector2.Zero, new Vector2(MailWindowWidth, 0));
        _mailWindow.Visible = false;
        var box = UiKit.VBox(_mailWindow, 10);
        _mailHeader = UiKit.Label(box, "우편함", WindowTitleFontSize, UiKit.Accent);

        var columns = UiKit.HBox(box, 12);
        var scroll = new ScrollContainer
        {
            CustomMinimumSize = new Vector2(MailListWidth, MailListHeight),
            HorizontalScrollMode = ScrollContainer.ScrollMode.Disabled
        };
        columns.AddChild(scroll);
        _mailList = UiKit.VBox(scroll, MailListSeparation);
        _mailList.SizeFlagsHorizontal = Control.SizeFlags.ExpandFill;

        var detail = UiKit.VBox(columns, 8);
        detail.SizeFlagsHorizontal = Control.SizeFlags.ExpandFill;
        _mailDetail = UiKit.Label(detail, "왼쪽에서 우편을 고르세요.", UiKit.TextFontSize);
        _mailDetail.AutowrapMode = TextServer.AutowrapMode.WordSmart;
        _mailDetail.CustomMinimumSize = new Vector2(MailDetailWidth, 0);
        _mailDetail.SizeFlagsVertical = Control.SizeFlags.ExpandFill;
        _mailDelete = UiKit.Button(detail, "삭제", () => _world.DeleteMail(_selectedMail));
        _mailDelete.Disabled = true;

        UiKit.Label(box, "M 또는 Esc로 닫기", UiKit.HintFontSize, UiKit.Muted);
    }

    public void ToggleMail()
    {
        _mailWindow.Visible = !_mailWindow.Visible;
        if (_mailWindow.Visible)
        {
            _bagWindow.Visible = false;
            _skillWindow.Visible = false;
        }
    }

    public void CloseWindows()
    {
        _bagWindow.Visible = false;
        _mailWindow.Visible = false;
        _skillWindow.Visible = false;
        CloseShop();
    }

    /// <param name="cutAtEnter">입장 스냅샷이 프레임에 다 못 실어 빠진 통 수(서버에는 있지만 화면에는 없다).</param>
    public void SetMails(IReadOnlyList<Packets.MailInfo> mails, Int32 cutAtEnter)
    {
        _mails = mails;
        _cutAtEnter = cutAtEnter;
        _mailCount.Text = $"{mails.Count}통";
        _mailHeader.Text = cutAtEnter > 0
            ? $"우편함  {mails.Count}통  (입장 때 {cutAtEnter}통은 한 번에 못 받음)"
            : $"우편함  {mails.Count}통";

        foreach (var child in _mailList.GetChildren())
        {
            child.QueueFree();
        }

        foreach (var mail in mails)
        {
            var row = UiKit.Button(_mailList, $"{mail.Title}\n{Remaining(mail.EndUt)}", () => SelectMail(mail.MailId));
            row.Alignment = HorizontalAlignment.Left;
            row.ClipText = true;
            row.ToggleMode = true;
            row.ButtonPressed = mail.MailId == _selectedMail;
        }

        if (mails.All(mail => mail.MailId != _selectedMail))
        {
            _selectedMail = 0;
        }

        ShowSelectedMail();
    }

    private void SelectMail(Int64 mailId)
    {
        _selectedMail = mailId;
        SetMails(_mails, _cutAtEnter);
    }

    private void ShowSelectedMail()
    {
        var found = _mails.FirstOrDefault(mail => mail.MailId == _selectedMail);
        _mailDelete.Disabled = _selectedMail == 0;
        if (_selectedMail == 0)
        {
            _mailDetail.Text = _mails.Count == 0 ? "받은 우편이 없습니다." : "왼쪽에서 우편을 고르세요.";
            return;
        }

        // 서버가 보낸 값 그대로: 정확히 왔는지 확인하는 화면이다.
        _mailDetail.Text =
            $"우편 ID   {found.MailId}\n" +
            $"제목      {found.Title}\n" +
            $"보낸 시각 {Time(found.SendUt)}  (sendUt {found.SendUt})\n" +
            $"만료 시각 {Time(found.EndUt)}  (endUt {found.EndUt}, {Remaining(found.EndUt)})\n" +
            $"본문 {System.Text.Encoding.UTF8.GetByteCount(found.Body)}바이트\n\n" +
            (found.Body.Length == 0 ? "(본문 없음)" : found.Body);
    }

    private static string Time(Int64 unixSeconds) =>
        DateTimeOffset.FromUnixTimeSeconds(unixSeconds).ToLocalTime().ToString("yyyy-MM-dd HH:mm:ss");

    private static string Remaining(Int64 endUt)
    {
        var left = TimeSpan.FromSeconds(endUt - DateTimeOffset.UtcNow.ToUnixTimeSeconds());
        return left <= TimeSpan.Zero ? "만료됨"
            : left.TotalDays >= 1 ? $"{(Int32)left.TotalDays}일 남음"
            : left.TotalHours >= 1 ? $"{(Int32)left.TotalHours}시간 남음"
            : $"{Math.Max(1, (Int32)left.TotalMinutes)}분 남음";
    }
}
