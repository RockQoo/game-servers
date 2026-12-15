using Godot;

namespace GameClient.Ui;

public static class UiKit
{
    /// <summary>한글이 나오는 시스템 글꼴.</summary>
    public static readonly SystemFont Font = new()
    {
        FontNames = ["Malgun Gothic", "Noto Sans CJK KR", "Apple SD Gothic Neo"],
    };

    public static readonly Color Accent = new("#f2c14e");
    public static readonly Color Muted = new("#9aa3ad");
    public static readonly Color Danger = new("#e56b6f");
    public static readonly Color Good = new("#7bd389");
    public static readonly Color Info = new("#7cc4f5");

    // 로그인·직업 선택 화면과 게임 HUD 가 같이 쓰는 글자 크기(제목·본문·작은 글·도움말)
    public const Int32 TitleFontSize = 30;
    public const Int32 TextFontSize = 14;
    public const Int32 SmallFontSize = 13;
    public const Int32 HintFontSize = 12;

    // 로그인·직업 선택 화면의 왼쪽 입력 패널
    public static readonly Vector2 FormPanelOffset = new(80, 0);
    public static readonly Vector2 FormPanelMinSize = new(420, 0);
    public const Int32 FormSeparation = 10;

    // 로그인·직업 선택 화면 뒤의 무대(카메라·원판). 오른쪽에 치우쳐 두어 왼쪽 입력 패널과 겹치지 않게 한다.
    public const float StageCenterX = 1.6f;
    public static readonly Vector3 StageCameraPosition = new(0, 2.6f, 7.5f);
    public static readonly Vector3 StageCameraRotationDegrees = new(-12, 0, 0);
    public const Int32 StageCameraFov = 50;
    public const float PedestalTopRadius = 4.2f;
    public const float PedestalBottomRadius = 4.4f;
    public const float PedestalHeight = 0.3f;
    public const Int32 PedestalRadialSegments = 64;
    public const float PedestalRoughness = 0.8f;
    public static readonly Vector3 PedestalPosition = new(StageCenterX, -0.15f, 0);

    private const Int32 BaseFontSize = 16;
    private const Int32 DefaultSeparation = 6;
    private const Int32 ControlHeight = 36;
    private const Int32 PanelCornerRadius = 10;
    private const Int32 PanelMargin = 12;
    private const Int32 ControlCornerRadius = 6;
    private const Int32 ControlMargin = 8;
    // 위아래 여백은 좌우 여백보다 좁게
    private const float VerticalMarginRatio = 0.6f;
    private const Int32 NameplateFontSize = 48;
    private const float NameplatePixelSize = 0.008f;
    private const Int32 NameplateOutlineSize = 10;

    private static readonly Color s_panelBackground = new(0.07f, 0.08f, 0.11f, 0.84f);
    private static readonly Color s_buttonNormal = new(0.18f, 0.2f, 0.26f, 0.95f);
    private static readonly Color s_buttonHover = new(0.26f, 0.29f, 0.37f, 0.95f);
    private static readonly Color s_buttonPressed = new(0.55f, 0.43f, 0.15f, 0.95f);
    private static readonly Color s_buttonDisabled = new(0.12f, 0.13f, 0.16f, 0.9f);
    private static readonly Color s_inputBackground = new(0.03f, 0.04f, 0.06f, 0.85f);
    private static readonly Color s_boxBorder = new(1, 1, 1, 0.12f);
    private static readonly Color s_labelShadow = new(0, 0, 0, 0.6f);
    private static readonly Color s_nameplateOutline = new(0, 0, 0, 0.8f);

    public static Theme CreateTheme()
    {
        var theme = new Theme { DefaultFont = Font, DefaultFontSize = BaseFontSize };
        theme.SetStylebox("panel", "PanelContainer", Box(s_panelBackground, PanelCornerRadius, PanelMargin));

        var normal = Box(s_buttonNormal, ControlCornerRadius, ControlMargin);
        var hover = Box(s_buttonHover, ControlCornerRadius, ControlMargin);
        var pressed = Box(s_buttonPressed, ControlCornerRadius, ControlMargin);
        theme.SetStylebox("normal", "Button", normal);
        theme.SetStylebox("hover", "Button", hover);
        theme.SetStylebox("pressed", "Button", pressed);
        theme.SetStylebox("disabled", "Button", Box(s_buttonDisabled, ControlCornerRadius, ControlMargin));
        theme.SetStylebox("focus", "Button", new StyleBoxEmpty());

        var input = Box(s_inputBackground, ControlCornerRadius, ControlMargin);
        theme.SetStylebox("normal", "LineEdit", input);
        var focus = (StyleBoxFlat)input.Duplicate();
        focus.BorderColor = Accent;
        theme.SetStylebox("focus", "LineEdit", focus);
        return theme;
    }

    private static StyleBoxFlat Box(Color background, Int32 radius, Int32 margin)
    {
        var box = new StyleBoxFlat
        {
            BgColor = background,
            BorderColor = s_boxBorder,
            ContentMarginLeft = margin,
            ContentMarginRight = margin,
            ContentMarginTop = margin * VerticalMarginRatio,
            ContentMarginBottom = margin * VerticalMarginRatio,
        };
        box.SetCornerRadiusAll(radius);
        box.SetBorderWidthAll(1);
        return box;
    }

    /// <summary>마우스는 아래(3D)로 흘려보낸다.</summary>
    public static Control ScreenRoot(Node parent, Theme theme)
    {
        var root = new Control { Theme = theme, MouseFilter = Control.MouseFilterEnum.Ignore };
        parent.AddChild(root);
        root.SetAnchorsAndOffsetsPreset(Control.LayoutPreset.FullRect);
        return root;
    }

    /// <summary>
    /// 앵커 점에서 성장 방향으로 자란다(오른쪽·아래 앵커는 화면 안쪽으로). <c>keepOffsets: true</c>가 핵심이다:
    /// 기본값(false)은 지금 위치를 지키려고 오프셋을 다시 계산해서 패널이 (0,0) 근처에 붙는다.
    /// </summary>
    public static PanelContainer Panel(Control parent, Control.LayoutPreset anchor, Vector2 offset, Vector2 minSize)
    {
        var panel = new PanelContainer { CustomMinimumSize = minSize };
        parent.AddChild(panel);
        panel.SetAnchorsPreset(anchor, keepOffsets: true);
        panel.OffsetLeft = panel.OffsetRight = offset.X;
        panel.OffsetTop = panel.OffsetBottom = offset.Y;
        panel.GrowHorizontal = anchor switch
        {
            Control.LayoutPreset.TopRight or Control.LayoutPreset.BottomRight or Control.LayoutPreset.CenterRight
                => Control.GrowDirection.Begin,
            Control.LayoutPreset.CenterTop or Control.LayoutPreset.Center or Control.LayoutPreset.CenterBottom
                => Control.GrowDirection.Both,
            _ => Control.GrowDirection.End,
        };
        panel.GrowVertical = anchor switch
        {
            Control.LayoutPreset.BottomLeft or Control.LayoutPreset.BottomRight or Control.LayoutPreset.CenterBottom
                => Control.GrowDirection.Begin,
            Control.LayoutPreset.CenterLeft or Control.LayoutPreset.Center or Control.LayoutPreset.CenterRight
                => Control.GrowDirection.Both,
            _ => Control.GrowDirection.End,
        };
        return panel;
    }

    public static VBoxContainer VBox(Node parent, Int32 separation = DefaultSeparation)
    {
        var box = new VBoxContainer();
        box.AddThemeConstantOverride("separation", separation);
        parent.AddChild(box);
        return box;
    }

    public static HBoxContainer HBox(Node parent, Int32 separation = DefaultSeparation)
    {
        var box = new HBoxContainer();
        box.AddThemeConstantOverride("separation", separation);
        parent.AddChild(box);
        return box;
    }

    public static Label Label(Node parent, string text, Int32 size = BaseFontSize, Color? color = null)
    {
        var label = new Label { Text = text };
        label.AddThemeFontSizeOverride("font_size", size);
        label.AddThemeColorOverride("font_shadow_color", s_labelShadow);
        if (color is { } value)
        {
            label.AddThemeColorOverride("font_color", value);
        }

        parent.AddChild(label);
        return label;
    }

    public static Button Button(Node parent, string text, Action onPressed, Int32 minWidth = 0)
    {
        var button = new Button
        {
            Text = text,
            CustomMinimumSize = new Vector2(minWidth, ControlHeight),
            FocusMode = Control.FocusModeEnum.None,
        };
        button.Pressed += onPressed;
        parent.AddChild(button);
        return button;
    }

    public static LineEdit Input(Node parent, string placeholder, string text = "", bool isSecret = false)
    {
        var input = new LineEdit
        {
            PlaceholderText = placeholder,
            Text = text,
            Secret = isSecret,
            CustomMinimumSize = new Vector2(0, ControlHeight),
            SizeFlagsHorizontal = Control.SizeFlags.ExpandFill,
        };
        parent.AddChild(input);
        return input;
    }

    public static void SetColor(Label label, Color color) => label.AddThemeColorOverride("font_color", color);

    public static Label3D Nameplate(string text, Vector3 position, Color color, Int32 size = NameplateFontSize) => new()
    {
        Text = text,
        Font = Font,
        FontSize = size,
        PixelSize = NameplatePixelSize,
        Position = position,
        Modulate = color,
        OutlineSize = NameplateOutlineSize,
        OutlineModulate = s_nameplateOutline,
        Billboard = BaseMaterial3D.BillboardModeEnum.Enabled,
        NoDepthTest = true,
        RenderPriority = 2,
    };

    /// <summary>입력 칸에 포커스가 있으면 이동 키를 받지 않는다.</summary>
    public static bool IsTyping(Viewport viewport) => viewport.GuiGetFocusOwner() is LineEdit;
}
