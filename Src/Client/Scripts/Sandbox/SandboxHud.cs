using GameClient.Ui;
using Godot;

namespace GameClient.Sandbox;

/// <summary>아래 퀵슬롯(쿨다운) + 왼쪽 위 조작법·설정·피해 집계. 직업을 바꾸면 새로 만든다.</summary>
public sealed class SandboxHud
{
    // 화면 가장자리 여백, 왼쪽 위 도움말 패널 폭(px)
    private const Int32 ScreenMargin = 16;
    private const Int32 HelpPanelWidth = 360;
    // 글자 크기: 제목 줄, 본문(도움말·상태·슬롯 번호·기술 이름), 남은 쿨다운
    private const Int32 HeaderFontSize = 20;
    private const Int32 BodyFontSize = 15;
    private const Int32 CooldownFontSize = 18;
    // 퀵슬롯 칸 크기(px)
    private const Int32 SlotWidth = 96;
    private const Int32 SlotHeight = 78;
    // 쿨다운 중인 칸을 흐리게
    private static readonly Vector2 s_helpPanelAt = new(ScreenMargin, ScreenMargin);
    private static readonly Color s_coolingTint = new(0.55f, 0.55f, 0.55f);

    private readonly (PanelContainer Panel, Label Cooldown)[] _slots;
    private readonly Label _status;
    private readonly Control _root;

    public SandboxHud(Node parent, Theme theme, SandboxKit kit)
    {
        var root = _root = UiKit.ScreenRoot(parent, theme);

        var help = UiKit.Panel(root, Control.LayoutPreset.TopLeft, s_helpPanelAt, new Vector2(HelpPanelWidth, 0));
        var box = UiKit.VBox(help, 4);
        UiKit.Label(box, $"전투 샌드박스 (서버 없음) · {kit.Name} · Tab 직업 바꾸기", HeaderFontSize, UiKit.Accent);
        UiKit.Label(box, $"WASD 이동 · Shift 달리기 · 같은 방향 두 번 = {(kit.DodgeBlink is null ? "구르기" : "점멸")}", BodyFontSize);
        UiKit.Label(box, kit.Slots.Any(skill => skill.IsAimed)
            ? "우클릭 마법 화살 · 1~6 누르고 있으면 범위, 떼면 시전(우클릭 취소, 움직이면 시전 취소) · 7 연쇄 번개 · 휠 확대"
            : "우클릭 기본 공격(연타 3단) · 1~9 기술(마우스 쪽으로) · 휠 확대", BodyFontSize);
        UiKit.Label(box, "L 왕복 지연 · H 히트스톱 · K 화면 흔들림 · R 집계 초기화", BodyFontSize, UiKit.Muted);
        _status = UiKit.Label(box, string.Empty, BodyFontSize, UiKit.Info);

        var bar = UiKit.Panel(root, Control.LayoutPreset.CenterBottom, new Vector2(0, -ScreenMargin), Vector2.Zero);
        var row = UiKit.HBox(bar, 6);
        _slots = new (PanelContainer, Label)[kit.Slots.Length];
        for (var i = 0; i < _slots.Length; i++)
        {
            var slot = new PanelContainer { CustomMinimumSize = new Vector2(SlotWidth, SlotHeight) };
            row.AddChild(slot);
            var inner = UiKit.VBox(slot, 0);
            UiKit.Label(inner, (i + 1).ToString(), BodyFontSize, UiKit.Accent);
            var name = UiKit.Label(inner, kit.Slots[i].Name, BodyFontSize);
            name.HorizontalAlignment = HorizontalAlignment.Center;
            var cooldown = UiKit.Label(inner, string.Empty, CooldownFontSize, UiKit.Danger);
            cooldown.HorizontalAlignment = HorizontalAlignment.Center;
            _slots[i] = (slot, cooldown);
        }
    }

    public void Free() => _root.QueueFree();

    public void Update(ReadOnlySpan<double> remaining, Int32 active, string status)
    {
        for (var i = 0; i < _slots.Length; i++)
        {
            var (panel, cooldown) = _slots[i];
            var left = remaining[i];
            cooldown.Text = left > 0 ? left.ToString("0.0") : string.Empty;
            panel.Modulate = i == active ? UiKit.Accent : left > 0 ? s_coolingTint : Colors.White;
        }

        _status.Text = status;
    }
}
