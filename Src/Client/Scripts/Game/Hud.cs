using GameClient.Net;
using GameClient.Ui;
using Godot;

namespace GameClient.Game;

/// <summary>가방·우편은 <c>HudInventory.cs</c>.</summary>
public partial class Hud : CanvasLayer
{
    private const Int32 MaxChatLines = 9;

    private readonly WorldScreen _world;
    private readonly Main _main;
    private readonly LoginInfo _login;
    private Label _zone = null!;
    private Label _process = null!;
    private Label _position = null!;
    private Label _server = null!;
    private Label _network = null!;
    private Label _others = null!;
    private SightCounts? _shownSight;
    private Label _gold = null!;
    private Tween? _goldTween;
    private Label _level = null!;
    private ProgressBar _exp = null!;
    private Label _hpText = null!;
    private ProgressBar _hpBar = null!;
    private Label _mpText = null!;
    private ProgressBar _mpBar = null!;
    private (Int32 Hp, Int32 MaxHp, Int32 Mp, Int32 MaxMp)? _shownResources;
    private Tween? _levelTween;
    private VBoxContainer _chatLines = null!;
    private LineEdit _chatInput = null!;
    private Label _toastTitle = null!;
    private Label _toastDetail = null!;
    private PanelContainer _toast = null!;
    private Tween? _toastTween;
    private Minimap _minimap = null!;
    private PanelContainer _botPanel = null!;
    private Label _botTitle = null!;
    private readonly List<(BotState State, Label Row)> _botRows = [];
    private (string Title, BotState State)? _shownBot;
    private Int32 _received;
    private Int32 _sent;

    public Hud(WorldScreen world, Main main, LoginInfo login)
    {
        _world = world;
        _main = main;
        _login = login;
    }

    public override void _Ready()
    {
        var root = UiKit.ScreenRoot(this, _main.Theme);
        BuildStatus(root);
        BuildMinimap(root);
        BuildChat(root);
        BuildToast(root);
        BuildHelp(root);
        BuildBotPanel(root);
        BuildInventory(root);
        BuildShopWindow(root);
    }

    public void CountReceived() => _received++;

    public void CountSent() => _sent++;

    public void Refresh(float x, float y, float serverX, float serverY, double rttMs, SightCounts sight, bool isTouring)
    {
        var zoneId = _world.ZoneId;
        _zone.Text = $"존 {zoneId}";
        _process.Text = $"{ZoneLayout.ProcessOf(zoneId)}{(isTouring ? "  ·  자동 순회 중" : string.Empty)}";
        _position.Text = $"내 좌표     {x,6:F1}, {y,6:F1}";
        _server.Text = float.IsNaN(serverX) ? "서버 확인   (기다리는 중)" : $"서버 확인   {serverX,6:F1}, {serverY,6:F1}";
        _network.Text = $"왕복 {(rttMs < 0 ? "-" : $"{rttMs:F1} ms")}  ·  받음 {_received}  ·  보냄 {_sent}";
        // 수가 바뀔 때만 다시 만든다: 매 프레임 문자열을 할당하지 않게.
        if (_shownSight != sight)
        {
            _shownSight = sight;
            _others.Text = sight.ToHudText();
        }
        _minimap.QueueRedraw();
    }

    public void SetGold(Int64 gold, Int64 gained)
    {
        _gold.Text = gained > 0 ? $"골드  {gold:N0}  (+{gained:N0})" : $"골드  {gold:N0}";
        SetDockGold(gold);
        if (gained <= 0)
        {
            return;
        }

        _goldTween?.Kill();
        _gold.Modulate = new Color(1.6f, 1.6f, 1.6f);
        _goldTween = CreateTween();
        _goldTween.TweenProperty(_gold, "modulate", Colors.White, 0.5);
        _goldTween.TweenInterval(0.7);
        _goldTween.TweenCallback(Callable.From(() => _gold.Text = $"골드  {gold:N0}"));
    }

    public void SetLevel(Packets.LevelInfo level, bool hasLeveledUp)
    {
        _level.Text = GameData.Levels.Describe(level);
        _exp.Value = GameData.Levels.ExpRatio(level);
        if (!hasLeveledUp)
        {
            return;
        }

        _levelTween?.Kill();
        _level.Modulate = new Color(1.8f, 1.8f, 1.2f);
        _levelTween = CreateTween();
        _levelTween.TweenProperty(_level, "modulate", Colors.White, 1.2);
    }

    /// <summary>내 HP·MP 막대. 매 프레임 불러도 값이 바뀔 때만 다시 쓴다. MP 는 나에게만 온다(Z2CMpNotify).</summary>
    public void SetResources(Int32 hp, Int32 maxHp, Int32 mp, Int32 maxMp)
    {
        if (_shownResources == (hp, maxHp, mp, maxMp))
        {
            return;
        }

        _shownResources = (hp, maxHp, mp, maxMp);
        _hpText.Text = $"HP  {hp} / {maxHp}";
        _hpBar.Value = maxHp > 0 ? (double)hp / maxHp : 0;
        _mpText.Text = $"MP  {mp} / {maxMp}";
        _mpBar.Value = maxMp > 0 ? (double)mp / maxMp : 0;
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

    public void AddChatLine(string who, string text, bool isMine) =>
        AddLine($"{who}: {text}", isMine ? UiKit.Accent : Colors.White);

    public void FocusChat() => _chatInput.GrabFocus();

    public void Toast(string title, string detail)
    {
        _toastTitle.Text = title;
        _toastDetail.Text = detail;
        _toastTween?.Kill();
        _toast.Modulate = Colors.White;
        _toastTween = CreateTween();
        _toastTween.TweenInterval(1.6);
        _toastTween.TweenProperty(_toast, "modulate:a", 0f, 0.6f);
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
        UiKit.Button(box, "로그인 화면으로", _world.ReturnToLogin);
    }

    private void BuildStatus(Control root)
    {
        var panel = UiKit.Panel(root, Control.LayoutPreset.TopLeft, new Vector2(16, 16), new Vector2(340, 0));
        var box = UiKit.VBox(panel, 2);
        UiKit.Label(box, _login.Name, 22, UiKit.Accent);
        UiKit.Label(box, $"playerId {_login.PlayerId}", 12, UiKit.Muted);
        box.AddChild(new HSeparator());
        _zone = UiKit.Label(box, "존 -", 26);
        _process = UiKit.Label(box, "-", 13, UiKit.Muted);
        box.AddChild(new HSeparator());
        _position = UiKit.Label(box, "-", 14);
        _server = UiKit.Label(box, "-", 14, UiKit.Good);
        _others = UiKit.Label(box, "-", 14);
        // 잔액은 입장 스냅샷(Z2CPlayerSnapshot)이 채운다.
        _gold = UiKit.Label(box, "골드  -", 15, LootView.ColorOf(LootView.Gold));
        // 로그인 결과의 값으로 시작해 입장 스냅샷·경험치 태스크로 덮는다.
        _level = UiKit.Label(box, GameData.Levels.Describe(_login.Level), 15, UiKit.Accent);
        _exp = Bar(box, UiKit.Accent, GameData.Levels.ExpRatio(_login.Level));
        _hpText = UiKit.Label(box, "HP  -", 14, UiKit.Danger);
        _hpBar = Bar(box, UiKit.Danger, 1);
        _mpText = UiKit.Label(box, "MP  -", 14, UiKit.Info);
        _mpBar = Bar(box, UiKit.Info, 1);
        _network = UiKit.Label(box, "-", 12, UiKit.Muted);
        foreach (var label in new[] { _position, _server })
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
        _minimap = new Minimap(_world)
        {
            CustomMinimumSize = new Vector2(mapWidth,
            mapWidth * ZoneLayout.ZoneRows / ZoneLayout.ZonesPerRow)
        };
        box.AddChild(_minimap);
        var legend = UiKit.HBox(box, 10);
        UiKit.Label(legend, "━ 같은 프로세스", 11, UiKit.Info);
        UiKit.Label(legend, "━ 프로세스 경계", 11, UiKit.Accent);
    }

    private void BuildChat(Control root)
    {
        var panel = UiKit.Panel(root, Control.LayoutPreset.BottomLeft, new Vector2(16, -16), new Vector2(480, 0));
        var box = UiKit.VBox(panel, 6);
        UiKit.Label(box, "같은 존 채팅", 13, UiKit.Muted);
        _chatLines = UiKit.VBox(box, 2);
        _chatLines.CustomMinimumSize = new Vector2(0, 200);
        _chatLines.Alignment = BoxContainer.AlignmentMode.End;
        _chatInput = UiKit.Input(box, "Enter로 채팅");
        _chatInput.MaxLength = 120;
        _chatInput.TextSubmitted += text =>
        {
            _world.SendChat(text);
            _chatInput.Clear();
            _chatInput.ReleaseFocus();
        };
        _chatInput.GuiInput += @event =>
        {
            if (@event is InputEventKey { Pressed: true, PhysicalKeycode: Key.Escape })
            {
                _chatInput.ReleaseFocus();
            }
        };
    }

    private void BuildToast(Control root)
    {
        _toast = UiKit.Panel(root, Control.LayoutPreset.CenterTop, new Vector2(0, 40), new Vector2(360, 0));
        _toast.Modulate = Colors.Transparent;
        _toast.MouseFilter = Control.MouseFilterEnum.Ignore;
        var box = UiKit.VBox(_toast, 2);
        _toastTitle = UiKit.Label(box, string.Empty, 30, UiKit.Accent);
        _toastDetail = UiKit.Label(box, string.Empty, 15);
        _toastTitle.HorizontalAlignment = HorizontalAlignment.Center;
        _toastDetail.HorizontalAlignment = HorizontalAlignment.Center;
    }

    private static void BuildHelp(Control root)
    {
        var panel = UiKit.Panel(root, Control.LayoutPreset.BottomRight, new Vector2(-16, -16), Vector2.Zero);
        var box = UiKit.VBox(panel, 2);
        UiKit.Label(box,
            "WASD 이동  ·  우클릭 끌기 화면 회전  ·  1~4 기술  ·  5 HP 물약  ·  6 MP 물약  ·  P PvP  ·  Enter 채팅  ·  I 가방  ·  M 우편  · " +
            " 휠 확대/축소  ·  F2 자동 순회  ·  F3 시야 격자  ·  F4 전투 표시  ·  H 히트스톱  ·  K 화면 흔들림", 13, UiKit.Muted);
        UiKit.Label(box,
            "F5 오프라인 경로에 지금 위치 추가(Shift+F5 지우기)  ·  F6 오프라인 시작(봇에게 맡기고 나가기)  ·  F7 봇 패널  ·  클릭 봇 고르기·상점 열기  ·  F 상점 " +
            "열기·닫기", 13, UiKit.Muted);
    }

    // 봇 행동 트리의 맨 위 가지를 우선순위 순서로 세로로 늘어놓고 지금 가지에 불을 켠다. 서버는 상태 하나만 보낸다(BotDisplay).
    private void BuildBotPanel(Control root)
    {
        _botPanel = UiKit.Panel(root, Control.LayoutPreset.TopRight, new Vector2(-16, 312), new Vector2(236, 0));
        _botPanel.Visible = false;
        var box = UiKit.VBox(_botPanel, 3);
        UiKit.Label(box, "봇 행동 트리", 13, UiKit.Muted);
        _botTitle = UiKit.Label(box, "-", 16, UiKit.Accent);
        box.AddChild(new HSeparator());
        foreach (var (state, name, _) in BotDisplay.Branches(BotState.None))
        {
            _botRows.Add((state, UiKit.Label(box, name, 15, UiKit.Muted)));
        }
    }

    /// <summary>title 이 null 이면 숨긴다. 바뀔 때만 글을 다시 쓴다.</summary>
    public void SetBotPanel(string? title, BotState state)
    {
        if (title is null)
        {
            _botPanel.Visible = false;
            _shownBot = null;
            return;
        }

        _botPanel.Visible = true;
        if (_shownBot == (title, state))
        {
            return;
        }

        _shownBot = (title, state);
        _botTitle.Text = title;
        var order = 1;
        foreach (var (branch, row) in _botRows)
        {
            var isLit = branch == state;
            row.Text = $"{(isLit ? "▶" : "  ")} {order++}. {BotDisplay.StateName(branch)}";
            UiKit.SetColor(row, isLit ? UiKit.Accent : UiKit.Muted);
        }
    }

    private void AddLine(string text, Color color)
    {
        var label = UiKit.Label(_chatLines, text, 14, color);
        label.AutowrapMode = TextServer.AutowrapMode.WordSmart;
        while (_chatLines.GetChildCount() > MaxChatLines)
        {
            var oldest = _chatLines.GetChild(0);
            _chatLines.RemoveChild(oldest);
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
                var isCurrent = world.HasEntered && zoneId == world.ZoneId;
                DrawRect(rect, new Color(ZoneLayout.GroundOf(zoneId)).Darkened(isCurrent ? 0f : 0.25f));
                var text = new Color(1, 1, 1, isCurrent ? 0.95f : 0.55f);
                DrawString(UiKit.Font, rect.Position + new Vector2(6, 18), $"{zoneId}", fontSize: 14, modulate: text);
                DrawString(UiKit.Font, rect.Position + new Vector2(6, 36), ZoneLayout.NameOf(zoneId),
                    HorizontalAlignment.Left, cell - 8, 11, text);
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
                        DrawLine(new Vector2(x, row * cell), new Vector2(x, (row + 1) * cell), EdgeColor(zoneId, east),
                            2);
                    }

                    if (ZoneLayout.IdAt(column, row + 1) is var south and not 0)
                    {
                        var y = (row + 1) * cell;
                        DrawLine(new Vector2(column * cell, y), new Vector2((column + 1) * cell, y),
                            EdgeColor(zoneId, south), 2);
                    }
                }
            }

            DrawRect(new Rect2(Vector2.Zero, Size), new Color(1, 1, 1, 0.3f), filled: false, width: 1);

            foreach (var (x, y, isFresh) in world.OtherPositions)
            {
                DrawCircle(ToMap(x, y), 4, new Color(1, 1, 1, isFresh ? 0.95f : 0.35f));
            }

            if (world.HasEntered)
            {
                var (x, y) = world.MyPosition;
                DrawCircle(ToMap(x, y), 6, Colors.Black);
                DrawCircle(ToMap(x, y), 5, UiKit.Accent);
            }
        }

        private static Color EdgeColor(UInt32 a, UInt32 b) =>
            ZoneLayout.IsSameProcess(a, b) ? UiKit.Info : UiKit.Accent;

        private Vector2 ToMap(float x, float y) =>
            new(x / ZoneLayout.WorldMaxX * Size.X, (1 - (y / ZoneLayout.WorldMaxY)) * Size.Y);
    }
}
