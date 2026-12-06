using Godot;

namespace GameClient.Ui;

/// <summary>.tscn 없이 코드로 화면을 짤 때 쓰는 작은 도구 모음.</summary>
public static class UiKit
{
    /// <summary>한글이 나오는 시스템 글꼴. 3D 이름표도 같은 글꼴을 쓴다.</summary>
    public static readonly SystemFont Font = new()
    {
        FontNames = ["Malgun Gothic", "Noto Sans CJK KR", "Apple SD Gothic Neo"],
    };

    public static readonly Color Accent = new("#f2c14e");
    public static readonly Color Muted = new("#9aa3ad");
    public static readonly Color Danger = new("#e56b6f");
    public static readonly Color Good = new("#7bd389");
    public static readonly Color Info = new("#7cc4f5");

    public static Theme CreateTheme()
    {
        var theme = new Theme { DefaultFont = Font, DefaultFontSize = 16 };
        theme.SetStylebox("panel", "PanelContainer", Box(new Color(0.07f, 0.08f, 0.11f, 0.84f), 10, 12));

        var normal = Box(new Color(0.18f, 0.2f, 0.26f, 0.95f), 6, 8);
        var hover = Box(new Color(0.26f, 0.29f, 0.37f, 0.95f), 6, 8);
        var pressed = Box(new Color(0.55f, 0.43f, 0.15f, 0.95f), 6, 8);
        theme.SetStylebox("normal", "Button", normal);
        theme.SetStylebox("hover", "Button", hover);
        theme.SetStylebox("pressed", "Button", pressed);
        theme.SetStylebox("disabled", "Button", Box(new Color(0.12f, 0.13f, 0.16f, 0.9f), 6, 8));
        theme.SetStylebox("focus", "Button", new StyleBoxEmpty());

        var input = Box(new Color(0.03f, 0.04f, 0.06f, 0.85f), 6, 8);
        theme.SetStylebox("normal", "LineEdit", input);
        var focus = (StyleBoxFlat)input.Duplicate();
        focus.BorderColor = Accent;
        theme.SetStylebox("focus", "LineEdit", focus);
        return theme;
    }

    private static StyleBoxFlat Box(Color background, int radius, int margin)
    {
        var box = new StyleBoxFlat
        {
            BgColor = background,
            BorderColor = new Color(1, 1, 1, 0.12f),
            ContentMarginLeft = margin,
            ContentMarginRight = margin,
            ContentMarginTop = margin * 0.6f,
            ContentMarginBottom = margin * 0.6f,
        };
        box.SetCornerRadiusAll(radius);
        box.SetBorderWidthAll(1);
        return box;
    }

    /// <summary>화면을 꽉 채우는 루트 컨트롤. 마우스는 아래(3D)로 흘려보낸다.</summary>
    public static Control ScreenRoot(Node parent, Theme theme)
    {
        var root = new Control { Theme = theme, MouseFilter = Control.MouseFilterEnum.Ignore };
        parent.AddChild(root);
        root.SetAnchorsAndOffsetsPreset(Control.LayoutPreset.FullRect);
        return root;
    }

    /// <summary>
    /// 앵커 점에 붙는 패널. 크기 0인 사각형을 앵커 점(+<paramref name="offset"/>)에 두고, 내용이 차면
    /// 성장 방향으로 커지게 한다. 그래서 오른쪽·아래 앵커는 화면 안쪽으로 자란다.
    /// <c>keepOffsets: true</c>가 핵심이다. 기본값(false)은 지금 위치를 지키려고 오프셋을 다시 계산해서
    /// 패널이 앵커가 아니라 (0,0) 근처에 붙는다.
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

    public static VBoxContainer VBox(Node parent, int separation = 6)
    {
        var box = new VBoxContainer();
        box.AddThemeConstantOverride("separation", separation);
        parent.AddChild(box);
        return box;
    }

    public static HBoxContainer HBox(Node parent, int separation = 6)
    {
        var box = new HBoxContainer();
        box.AddThemeConstantOverride("separation", separation);
        parent.AddChild(box);
        return box;
    }

    public static Label Label(Node parent, string text, int size = 16, Color? color = null)
    {
        var label = new Label { Text = text };
        label.AddThemeFontSizeOverride("font_size", size);
        label.AddThemeColorOverride("font_shadow_color", new Color(0, 0, 0, 0.6f));
        if (color is { } value)
        {
            label.AddThemeColorOverride("font_color", value);
        }

        parent.AddChild(label);
        return label;
    }

    public static Button Button(Node parent, string text, Action onPressed, int minWidth = 0)
    {
        var button = new Button
        {
            Text = text,
            CustomMinimumSize = new Vector2(minWidth, 36),
            FocusMode = Control.FocusModeEnum.None,
        };
        button.Pressed += onPressed;
        parent.AddChild(button);
        return button;
    }

    public static LineEdit Input(Node parent, string placeholder, string text = "", bool secret = false)
    {
        var input = new LineEdit
        {
            PlaceholderText = placeholder,
            Text = text,
            Secret = secret,
            CustomMinimumSize = new Vector2(0, 36),
            SizeFlagsHorizontal = Control.SizeFlags.ExpandFill,
        };
        parent.AddChild(input);
        return input;
    }

    public static void SetColor(Label label, Color color) => label.AddThemeColorOverride("font_color", color);

    /// <summary>머리 위 이름표. 화면을 늘 바라보고 다른 물체에 가려지지 않는다.</summary>
    public static Label3D Nameplate(string text, Vector3 position, Color color, int size = 48) => new()
    {
        Text = text,
        Font = Font,
        FontSize = size,
        PixelSize = 0.008f,
        Position = position,
        Modulate = color,
        OutlineSize = 10,
        OutlineModulate = new Color(0, 0, 0, 0.8f),
        Billboard = BaseMaterial3D.BillboardModeEnum.Enabled,
        NoDepthTest = true,
        RenderPriority = 2,
    };

    /// <summary>글자 입력 중인가. 입력 칸에 포커스가 있으면 이동 키를 받지 않는다.</summary>
    public static bool Typing(Viewport viewport) => viewport.GuiGetFocusOwner() is LineEdit;
}
