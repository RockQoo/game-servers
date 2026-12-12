using GameClient.Net;
using GameClient.Ui;
using Godot;

namespace GameClient.Game;

/// <summary>가방·우편은 <c>HudInventory.cs</c>.</summary>
public partial class Hud : CanvasLayer
{
    private const int MaxChatLines = 9;

    private readonly WorldScreen world_;
    private readonly Main main_;
    private readonly LoginInfo login_;
    private Label zone_ = null!;
    private Label process_ = null!;
    private Label position_ = null!;
    private Label server_ = null!;
    private Label network_ = null!;
    private Label others_ = null!;
    private SightCounts? shownSight_;
    private Label gold_ = null!;
    private Tween? goldTween_;
    private Label level_ = null!;
    private ProgressBar exp_ = null!;
    private Label hpText_ = null!;
    private ProgressBar hpBar_ = null!;
    private Label mpText_ = null!;
    private ProgressBar mpBar_ = null!;
    private (int Hp, int MaxHp, int Mp, int MaxMp)? shownResources_;
    private Tween? levelTween_;
    private VBoxContainer chatLines_ = null!;
    private LineEdit chatInput_ = null!;
    private Label toastTitle_ = null!;
    private Label toastDetail_ = null!;
    private PanelContainer toast_ = null!;
    private Tween? toastTween_;
    private Minimap minimap_ = null!;
    private PanelContainer botPanel_ = null!;
    private Label botTitle_ = null!;
    private readonly List<(BotState State, Label Row)> botRows_ = [];
    private (string Title, BotState State)? shownBot_;
    private int received_;
    private int sent_;

    public Hud(WorldScreen world, Main main, LoginInfo login)
    {
        world_ = world;
        main_ = main;
        login_ = login;
    }

    public override void _Ready()
    {
        var root = UiKit.ScreenRoot(this, main_.Theme);
        BuildStatus(root);
        BuildMinimap(root);
        BuildChat(root);
        BuildToast(root);
        BuildHelp(root);
        BuildBotPanel(root);
        BuildInventory(root);
        BuildShopWindow(root);
    }

    public void CountReceived() => received_++;

    public void CountSent() => sent_++;

    public void Refresh(float x, float y, float serverX, float serverY, double rttMs, SightCounts sight, bool tour)
    {
        var zoneId = world_.ZoneId;
        zone_.Text = $"존 {zoneId}";
        process_.Text = $"{ZoneLayout.ProcessOf(zoneId)}{(tour ? "  ·  자동 순회 중" : string.Empty)}";
        position_.Text = $"내 좌표     {x,6:F1}, {y,6:F1}";
        server_.Text = float.IsNaN(serverX) ? "서버 확인   (기다리는 중)" : $"서버 확인   {serverX,6:F1}, {serverY,6:F1}";
        network_.Text = $"왕복 {(rttMs < 0 ? "-" : $"{rttMs:F1} ms")}  ·  받음 {received_}  ·  보냄 {sent_}";
        // 수가 바뀔 때만 다시 만든다: 매 프레임 문자열을 할당하지 않게.
        if (shownSight_ != sight)
        {
            shownSight_ = sight;
            others_.Text = sight.ToHudText();
        }
        minimap_.QueueRedraw();
    }

    public void SetGold(long gold, long gained)
    {
        gold_.Text = gained > 0 ? $"골드  {gold:N0}  (+{gained:N0})" : $"골드  {gold:N0}";
        SetDockGold(gold);
        if (gained <= 0)
        {
            return;
        }

        goldTween_?.Kill();
        gold_.Modulate = new Color(1.6f, 1.6f, 1.6f);
        goldTween_ = CreateTween();
        goldTween_.TweenProperty(gold_, "modulate", Colors.White, 0.5);
        goldTween_.TweenInterval(0.7);
        goldTween_.TweenCallback(Callable.From(() => gold_.Text = $"골드  {gold:N0}"));
    }

    public void SetLevel(Packets.LevelInfo level, bool leveledUp)
    {
        level_.Text = GameData.Levels.Describe(level);
        exp_.Value = GameData.Levels.ExpRatio(level);
        if (!leveledUp)
        {
            return;
        }

        levelTween_?.Kill();
        level_.Modulate = new Color(1.8f, 1.8f, 1.2f);
        levelTween_ = CreateTween();
        levelTween_.TweenProperty(level_, "modulate", Colors.White, 1.2);
    }

    /// <summary>내 HP·MP 막대. 매 프레임 불러도 값이 바뀔 때만 다시 쓴다. MP 는 나에게만 온다(Z2CMpNotify).</summary>
    public void SetResources(int hp, int maxHp, int mp, int maxMp)
    {
        if (shownResources_ == (hp, maxHp, mp, maxMp))
        {
            return;
        }

        shownResources_ = (hp, maxHp, mp, maxMp);
        hpText_.Text = $"HP  {hp} / {maxHp}";
        hpBar_.Value = maxHp > 0 ? (double)hp / maxHp : 0;
        mpText_.Text = $"MP  {mp} / {maxMp}";
        mpBar_.Value = maxMp > 0 ? (double)mp / maxMp : 0;
    }

    private static ProgressBar Bar(Control parent, Color fill, double value)
    {
        var bar = new ProgressBar
        {
            MinValue = 0,
            MaxValue = 1,
            Step = 0,
            ShowPercentage = false,
            CustomMinimumSize = new Vector2(0, 6),
            Value = value,
        };
        bar.AddThemeStyleboxOverride("background", new StyleBoxFlat { BgColor = new Color(1, 1, 1, 0.12f) });
        bar.AddThemeStyleboxOverride("fill", new StyleBoxFlat { BgColor = fill });
        parent.AddChild(bar);
        return bar;
    }

    public void AddSystemLine(string text) => AddLine($"· {text}", UiKit.Info);

    public void AddChatLine(string who, string text, bool mine) => AddLine($"{who}: {text}", mine ? UiKit.Accent : Colors.White);

    public void FocusChat() => chatInput_.GrabFocus();

    public void Toast(string title, string detail)
    {
        toastTitle_.Text = title;
        toastDetail_.Text = detail;
        toastTween_?.Kill();
        toast_.Modulate = Colors.White;
        toastTween_ = CreateTween();
        toastTween_.TweenInterval(1.6);
        toastTween_.TweenProperty(toast_, "modulate:a", 0f, 0.6f);
    }

    public void ShowDisconnected(string reason)
    {
        var root = GetChild<Control>(0);
        var shade = new ColorRect { Color = new Color(0, 0, 0, 0.55f) };
        root.AddChild(shade);
        shade.SetAnchorsAndOffsetsPreset(Control.LayoutPreset.FullRect);
        var panel = UiKit.Panel(root, Control.LayoutPreset.Center, Vector2.Zero, new Vector2(420, 0));
        var box = UiKit.VBox(panel, 12);
        UiKit.Label(box, "서버 연결이 끊겼습니다", 22, UiKit.Danger);
        var detail = UiKit.Label(box, reason, 14, UiKit.Muted);
        detail.AutowrapMode = TextServer.AutowrapMode.WordSmart;
        UiKit.Button(box, "로그인 화면으로", world_.ReturnToLogin);
    }

    private void BuildStatus(Control root)
    {
        var panel = UiKit.Panel(root, Control.LayoutPreset.TopLeft, new Vector2(16, 16), new Vector2(340, 0));
        var box = UiKit.VBox(panel, 2);
        UiKit.Label(box, login_.Name, 22, UiKit.Accent);
        UiKit.Label(box, $"playerId {login_.PlayerId}", 12, UiKit.Muted);
        box.AddChild(new HSeparator());
        zone_ = UiKit.Label(box, "존 -", 26);
        process_ = UiKit.Label(box, "-", 13, UiKit.Muted);
        box.AddChild(new HSeparator());
        position_ = UiKit.Label(box, "-", 14);
        server_ = UiKit.Label(box, "-", 14, UiKit.Good);
        others_ = UiKit.Label(box, "-", 14);
        // 잔액은 입장 스냅샷(Z2CPlayerSnapshot)이 채운다.
        gold_ = UiKit.Label(box, "골드  -", 15, LootView.ColorOf(LootView.Gold));
        // 로그인 결과의 값으로 시작해 입장 스냅샷·경험치 태스크로 덮는다.
        level_ = UiKit.Label(box, GameData.Levels.Describe(login_.Level), 15, UiKit.Accent);
        exp_ = Bar(box, UiKit.Accent, GameData.Levels.ExpRatio(login_.Level));
        hpText_ = UiKit.Label(box, "HP  -", 14, UiKit.Danger);
        hpBar_ = Bar(box, UiKit.Danger, 1);
        mpText_ = UiKit.Label(box, "MP  -", 14, UiKit.Info);
        mpBar_ = Bar(box, UiKit.Info, 1);
        network_ = UiKit.Label(box, "-", 12, UiKit.Muted);
        foreach (var label in new[] { position_, server_ })
        {
            label.AddThemeFontOverride("font", new SystemFont { FontNames = ["Consolas", "Malgun Gothic"] });
        }
    }

    private void BuildMinimap(Control root)
    {
        var panel = UiKit.Panel(root, Control.LayoutPreset.TopRight, new Vector2(-16, 16), new Vector2(0, 0));
        var box = UiKit.VBox(panel, 6);
        UiKit.Label(box, "월드 지도", 13, UiKit.Muted);
        // 존 칸이 정사각형이 되게 월드 가로:세로 비율을 따른다.
        const float mapWidth = 300f;
        minimap_ = new Minimap(world_) { CustomMinimumSize = new Vector2(mapWidth, mapWidth * ZoneLayout.ZoneRows / ZoneLayout.ZonesPerRow) };
        box.AddChild(minimap_);
        var legend = UiKit.HBox(box, 10);
        UiKit.Label(legend, "━ 같은 프로세스", 11, UiKit.Info);
        UiKit.Label(legend, "━ 프로세스 경계", 11, UiKit.Accent);
    }

    private void BuildChat(Control root)
    {
        var panel = UiKit.Panel(root, Control.LayoutPreset.BottomLeft, new Vector2(16, -16), new Vector2(480, 0));
        var box = UiKit.VBox(panel, 6);
        UiKit.Label(box, "같은 존 채팅", 13, UiKit.Muted);
        chatLines_ = UiKit.VBox(box, 2);
        chatLines_.CustomMinimumSize = new Vector2(0, 200);
        chatLines_.Alignment = BoxContainer.AlignmentMode.End;
        chatInput_ = UiKit.Input(box, "Enter로 채팅");
        chatInput_.MaxLength = 120;
        chatInput_.TextSubmitted += text =>
        {
            world_.SendChat(text);
            chatInput_.Clear();
            chatInput_.ReleaseFocus();
        };
        chatInput_.GuiInput += @event =>
        {
            if (@event is InputEventKey { Pressed: true, PhysicalKeycode: Key.Escape })
            {
                chatInput_.ReleaseFocus();
            }
        };
    }

    private void BuildToast(Control root)
    {
        toast_ = UiKit.Panel(root, Control.LayoutPreset.CenterTop, new Vector2(0, 40), new Vector2(360, 0));
        toast_.Modulate = Colors.Transparent;
        toast_.MouseFilter = Control.MouseFilterEnum.Ignore;
        var box = UiKit.VBox(toast_, 2);
        toastTitle_ = UiKit.Label(box, string.Empty, 30, UiKit.Accent);
        toastDetail_ = UiKit.Label(box, string.Empty, 15);
        toastTitle_.HorizontalAlignment = HorizontalAlignment.Center;
        toastDetail_.HorizontalAlignment = HorizontalAlignment.Center;
    }

    private static void BuildHelp(Control root)
    {
        var panel = UiKit.Panel(root, Control.LayoutPreset.BottomRight, new Vector2(-16, -16), Vector2.Zero);
        var box = UiKit.VBox(panel, 2);
        UiKit.Label(box, "WASD 이동  ·  우클릭 끌기 화면 회전  ·  1~4 기술  ·  5 HP 물약  ·  6 MP 물약  ·  P PvP  ·  Enter 채팅  ·  I 가방  ·  M 우편  ·  휠 확대/축소  ·  F2 자동 순회  ·  F3 시야 격자  ·  F4 전투 표시  ·  H 히트스톱  ·  K 화면 흔들림", 13, UiKit.Muted);
        UiKit.Label(box, "F5 오프라인 경로에 지금 위치 추가(Shift+F5 지우기)  ·  F6 오프라인 시작(봇에게 맡기고 나가기)  ·  F7 봇 패널  ·  클릭 봇 고르기·상점 열기  ·  F 상점 열기·닫기", 13, UiKit.Muted);
    }

    // 봇 행동 트리의 맨 위 가지를 우선순위 순서로 세로로 늘어놓고 지금 가지에 불을 켠다. 서버는 상태 하나만 보낸다(BotDisplay).
    private void BuildBotPanel(Control root)
    {
        botPanel_ = UiKit.Panel(root, Control.LayoutPreset.TopRight, new Vector2(-16, 312), new Vector2(236, 0));
        botPanel_.Visible = false;
        var box = UiKit.VBox(botPanel_, 3);
        UiKit.Label(box, "봇 행동 트리", 13, UiKit.Muted);
        botTitle_ = UiKit.Label(box, "-", 16, UiKit.Accent);
        box.AddChild(new HSeparator());
        foreach (var (state, name, _) in BotDisplay.Branches(BotState.None))
        {
            botRows_.Add((state, UiKit.Label(box, name, 15, UiKit.Muted)));
        }
    }

    /// <summary>title 이 null 이면 숨긴다. 바뀔 때만 글을 다시 쓴다.</summary>
    public void SetBotPanel(string? title, BotState state)
    {
        if (title is null)
        {
            botPanel_.Visible = false;
            shownBot_ = null;
            return;
        }

        botPanel_.Visible = true;
        if (shownBot_ == (title, state))
        {
            return;
        }

        shownBot_ = (title, state);
        botTitle_.Text = title;
        var order = 1;
        foreach (var (branch, row) in botRows_)
        {
            var lit = branch == state;
            row.Text = $"{(lit ? "▶" : "  ")} {order++}. {BotDisplay.StateName(branch)}";
            UiKit.SetColor(row, lit ? UiKit.Accent : UiKit.Muted);
        }
    }

    private void AddLine(string text, Color color)
    {
        var label = UiKit.Label(chatLines_, text, 14, color);
        label.AutowrapMode = TextServer.AutowrapMode.WordSmart;
        while (chatLines_.GetChildCount() > MaxChatLines)
        {
            var oldest = chatLines_.GetChild(0);
            chatLines_.RemoveChild(oldest);
            oldest.QueueFree();
        }
    }

    private sealed partial class Minimap(WorldScreen world) : Control
    {
        public override void _Draw()
        {
            var cell = Size.X / ZoneLayout.ZonesPerRow;
            foreach (var zoneId in ZoneLayout.Ids)
            {
                var (column, row) = ZoneLayout.CellOf(zoneId);
                var rect = new Rect2(column * cell, row * cell, cell, cell);
                var current = world.Entered && zoneId == world.ZoneId;
                DrawRect(rect, new Color(ZoneLayout.GroundOf(zoneId)).Darkened(current ? 0f : 0.25f));
                var text = new Color(1, 1, 1, current ? 0.95f : 0.55f);
                DrawString(UiKit.Font, rect.Position + new Vector2(6, 18), $"{zoneId}", fontSize: 14, modulate: text);
                DrawString(UiKit.Font, rect.Position + new Vector2(6, 36), ZoneLayout.NameOf(zoneId), HorizontalAlignment.Left, cell - 8, 11, text);
            }

            // 행 0 이 위쪽이라 지도 칸 좌표가 그대로 열·행이다.
            for (var row = 0; row < ZoneLayout.ZoneRows; row++)
            {
                for (var column = 0; column < ZoneLayout.ZonesPerRow; column++)
                {
                    var zoneId = ZoneLayout.IdAt(column, row);
                    if (ZoneLayout.IdAt(column + 1, row) is var east and not 0)
                    {
                        var x = (column + 1) * cell;
                        DrawLine(new Vector2(x, row * cell), new Vector2(x, (row + 1) * cell), EdgeColor(zoneId, east), 2);
                    }

                    if (ZoneLayout.IdAt(column, row + 1) is var south and not 0)
                    {
                        var y = (row + 1) * cell;
                        DrawLine(new Vector2(column * cell, y), new Vector2((column + 1) * cell, y), EdgeColor(zoneId, south), 2);
                    }
                }
            }

            DrawRect(new Rect2(Vector2.Zero, Size), new Color(1, 1, 1, 0.3f), filled: false, width: 1);

            foreach (var (x, y, fresh) in world.OtherPositions)
            {
                DrawCircle(ToMap(x, y), 4, new Color(1, 1, 1, fresh ? 0.95f : 0.35f));
            }

            if (world.Entered)
            {
                var (x, y) = world.MyPosition;
                DrawCircle(ToMap(x, y), 6, Colors.Black);
                DrawCircle(ToMap(x, y), 5, UiKit.Accent);
            }
        }

        private static Color EdgeColor(uint a, uint b) => ZoneLayout.SameProcess(a, b) ? UiKit.Info : UiKit.Accent;

        private Vector2 ToMap(float x, float y) =>
            new(x / ZoneLayout.WorldMaxX * Size.X, (1 - (y / ZoneLayout.WorldMaxY)) * Size.Y);
    }
}
