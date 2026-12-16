using GameClient.Net;
using GameClient.Ui;
using Godot;

namespace GameClient.Game;

/// <summary>
/// 화면 아래 퀵슬롯 1~0. 칸에 아이콘이 아직 없어 이름 글자를 쓴다. 쿨다운은 어두운 덮개가 아래로 줄어들고 남은 초를 띄운다.
/// 끌어 놓기: 기술 창·가방 물약 → 칸, 칸 → 칸(바꾸기), 칸 → 밖(비우기). 배치를 바꾸는 것은 WorldScreen 이 하고 다시 넘겨준다.
/// </summary>
public partial class Hud
{
    private const Int32 QuickSlotSize = 56;
    private const Int32 QuickSlotSeparation = 2;
    private const Int32 QuickKeyFontSize = 11;
    private const Int32 QuickNameFontSize = 11;
    private const Int32 QuickSecondsFontSize = 18;
    // 이름은 키 번호 줄 아래에
    private const Int32 QuickNameTop = 8;
    // 이보다 긴 이름은 첫 칸 띄움에서 줄을 바꾼다(한글은 음절마다 끊겨 저절로 줄 바꿈을 쓰지 않는다)
    private const Int32 QuickNameOneLineChars = 4;
    private const float QuickTenthsPerSecond = 10f;
    private const string DragSlotPrefix = "slot:";
    private static readonly Color s_quickCover = new(0, 0, 0, 0.62f);
    private static readonly Color s_quickDim = new(0.55f, 0.55f, 0.6f, 0.75f);

    private sealed class QuickCell(PanelContainer panel, Label name, ColorRect cover, Label seconds, Label count)
    {
        public PanelContainer Panel { get; } = panel;
        public Label Name { get; } = name;
        public ColorRect Cover { get; } = cover;
        public Label Seconds { get; } = seconds;
        public Label Count { get; } = count;
        public QuickSlot Slot { get; set; } = QuickSlot.Empty;
        // 처음 한 번은 꼭 그리게 있을 수 없는 값
        public QuickSlotState Shown { get; set; } = new(-1f, -1, false, QuickSlotState.NoCount);
    }

    private readonly QuickCell[] _quickCells = new QuickCell[QuickSlotLayout.Count];
    // 끌기를 시작한 칸(-1 = 없음). 놓을 곳 없이 끝나면 그 칸을 비운다.
    private Int32 _draggingQuickSlot = -1;

    // 가방·우편 아이콘과 같은 높이(도움말 패널 바로 위), 가운데
    private void BuildQuickSlots(Control root)
    {
        var bar = UiKit.Panel(root, Control.LayoutPreset.CenterBottom, new Vector2(0, -DockBottomOffset), Vector2.Zero);
        var row = UiKit.HBox(bar, QuickSlotSeparation);
        for (var index = 0; index < QuickSlotLayout.Count; index++)
        {
            _quickCells[index] = BuildQuickCell(row, index);
        }
    }

    private QuickCell BuildQuickCell(Control row, Int32 index)
    {
        var panel = Slot(string.Empty);
        panel.CustomMinimumSize = new Vector2(QuickSlotSize, QuickSlotSize);
        row.AddChild(panel);
        var content = new Control { MouseFilter = Control.MouseFilterEnum.Ignore };
        panel.AddChild(content);
        var name = FullRectLabel(content, QuickNameFontSize, HorizontalAlignment.Center, VerticalAlignment.Center);
        name.OffsetTop = QuickNameTop;
        // 위 앵커만 움직여 덮개가 아래로 줄어든다(UpdateQuickSlots)
        var cover = new ColorRect
        {
            Color = s_quickCover,
            MouseFilter = Control.MouseFilterEnum.Ignore,
            AnchorRight = 1,
            AnchorTop = 1,
            AnchorBottom = 1,
        };
        content.AddChild(cover);
        var seconds = FullRectLabel(content, QuickSecondsFontSize, HorizontalAlignment.Center,
            VerticalAlignment.Center);
        var key = FullRectLabel(content, QuickKeyFontSize, HorizontalAlignment.Left, VerticalAlignment.Top);
        key.Text = QuickSlotLayout.KeyName(index);
        UiKit.SetColor(key, UiKit.Accent);
        var count = FullRectLabel(content, QuickKeyFontSize, HorizontalAlignment.Right, VerticalAlignment.Bottom);
        WireQuickCell(panel, index);
        return new QuickCell(panel, name, cover, seconds, count);
    }

    private void WireQuickCell(Control panel, Int32 index)
    {
        panel.SetDragForwarding(Callable.From((Vector2 _) => QuickSlotDragData(index)),
            Callable.From((Vector2 _, Variant data) => CanDropOnQuickSlot(data)),
            Callable.From((Vector2 _, Variant data) => DropOnQuickSlot(index, data)));
        ShowTipOnRightClick(panel);
    }

    private static Label FullRectLabel(Control parent, Int32 size, HorizontalAlignment horizontal,
        VerticalAlignment vertical)
    {
        var label = UiKit.Label(parent, string.Empty, size);
        label.SetAnchorsAndOffsetsPreset(Control.LayoutPreset.FullRect);
        label.HorizontalAlignment = horizontal;
        label.VerticalAlignment = vertical;
        label.MouseFilter = Control.MouseFilterEnum.Ignore;
        return label;
    }

    public void SetQuickSlots(QuickSlotLayout layout)
    {
        for (var index = 0; index < QuickSlotLayout.Count; index++)
        {
            var cell = _quickCells[index];
            cell.Slot = layout[index];
            cell.Name.Text = SlotLabel(QuickSlotName(cell.Slot));
            cell.Panel.TooltipText = QuickSlotTooltip(cell.Slot, index);
        }
    }

    /// <summary>매 프레임 불러도 바뀐 칸만 다시 그린다.</summary>
    public void UpdateQuickSlots(ReadOnlySpan<QuickSlotState> states)
    {
        for (var index = 0; index < QuickSlotLayout.Count; index++)
        {
            var cell = _quickCells[index];
            var state = states[index];
            if (cell.Shown == state)
            {
                continue;
            }

            cell.Shown = state;
            cell.Cover.AnchorTop = 1f - state.CoverRatio;
            cell.Seconds.Text = state.TenthsLeft > 0 ? $"{state.TenthsLeft / QuickTenthsPerSecond:0.0}" : string.Empty;
            // 쿨다운 중엔 이름 대신 남은 초만: 글자가 겹치지 않게
            cell.Name.Visible = state.TenthsLeft <= 0;
            cell.Count.Text = state.Count == QuickSlotState.NoCount ? string.Empty : $"{state.Count}";
            cell.Panel.Modulate = state.IsDim ? s_quickDim : Colors.White;
        }
    }

    private static string QuickSlotName(QuickSlot slot) => slot.Kind switch
    {
        QuickSlotKind.Skill => GameData.Instance.Get<SkillSpec>(slot.Id)?.Name ?? $"기술 {slot.Id}",
        QuickSlotKind.Item => LootView.NameOf(slot.Id),
        _ => string.Empty,
    };

    private static string SlotLabel(string name)
    {
        var space = name.IndexOf(' ');
        return name.Length > QuickNameOneLineChars && space > 0 ? $"{name[..space]}\n{name[(space + 1)..]}" : name;
    }

    private static string QuickSlotTooltip(QuickSlot slot, Int32 index)
    {
        var key = QuickSlotLayout.KeyName(index);
        return slot.Kind switch
        {
            QuickSlotKind.Skill when GameData.Instance.Get<SkillSpec>(slot.Id) is { } skill =>
                $"{key}  {skill.Describe()}  MP {skill.MpCost}\n끌어서 다른 칸과 바꾸기 · 밖으로 끌면 비우기",
            QuickSlotKind.Item => $"{key}  {DescribeItem(slot.Id)}\n끌어서 다른 칸과 바꾸기 · 밖으로 끌면 비우기",
            _ => $"{key}  빈 칸 (K 기술 창에서 끌어다 놓기)",
        };
    }

    private Variant QuickSlotDragData(Int32 index)
    {
        var cell = _quickCells[index];
        if (cell.Slot.IsEmpty)
        {
            return default;
        }

        _draggingQuickSlot = index;
        cell.Panel.SetDragPreview(DragPreview(QuickSlotName(cell.Slot)));
        return $"{DragSlotPrefix}{index}";
    }

    private static bool CanDropOnQuickSlot(Variant data) =>
        data.VariantType == Variant.Type.String
        && (data.AsString().StartsWith(DragSlotPrefix, StringComparison.Ordinal)
            || QuickSlot.Decode(data.AsString()) is { IsEmpty: false });

    private void DropOnQuickSlot(Int32 index, Variant data)
    {
        var text = data.AsString();
        if (text.StartsWith(DragSlotPrefix, StringComparison.Ordinal)
            && Int32.TryParse(text.AsSpan(DragSlotPrefix.Length), out var from))
        {
            _world.SwapQuickSlots(from, index);
        }
        else if (QuickSlot.Decode(text) is { IsEmpty: false } slot)
        {
            _world.PlaceQuickSlot(index, slot);
        }
    }

    // 끌기는 화면 전체에 끝났다고 알린다(Godot NOTIFICATION_DRAG_END). 칸 밖에 놓았으면 성공하지 않은 끌기다.
    public override void _Notification(Int32 what)
    {
        if (what != NotificationDragEnd || _draggingQuickSlot < 0)
        {
            return;
        }

        if (!GetViewport().GuiIsDragSuccessful())
        {
            _world.ClearQuickSlot(_draggingQuickSlot);
        }

        _draggingQuickSlot = -1;
    }

    private static Label DragPreview(string text)
    {
        var label = new Label { Text = text };
        label.AddThemeFontSizeOverride("font_size", UiKit.TextFontSize);
        label.AddThemeColorOverride("font_color", UiKit.Accent);
        return label;
    }
}
