using GameClient.Net;
using GameClient.Ui;
using Godot;

namespace GameClient.Game;

/// <summary>
/// 상점 창(사기·팔기 탭). 품목·값은 클라이언트가 같은 csv 에서 읽고, 결과는 서버의 태스크(골드·가방)와 결과 패킷으로 온다.
/// 골드·가방이 바뀔 때마다 줄을 다시 만든다(살 수 있는 개수·가진 수가 바뀐다).
/// </summary>
public partial class Hud
{
    private PanelContainer _shopWindow = null!;
    private Label _shopTitle = null!;
    private Label _shopGold = null!;
    private VBoxContainer _buyRows = null!;
    private VBoxContainer _sellRows = null!;
    private IReadOnlyList<ItemRow> _shopItems = [];
    private Int64 _shopGoldValue;
    private IReadOnlyList<Packets.ItemStack> _shopBagItems = [];

    private const Int32 ShopWindowWidth = 460;
    private const Int32 ShopTabsHeight = 260;
    private static readonly Vector2 s_shopSwatchSize = new(18, 18);
    private const Int32 CountBoxWidth = 80;

    public bool IsShopOpen => _shopWindow.Visible;

    private void BuildShopWindow(Control root)
    {
        _shopWindow = UiKit.Panel(root, Control.LayoutPreset.CenterRight, new Vector2(-ScreenMargin, 0),
            new Vector2(ShopWindowWidth, 0));
        _shopWindow.Visible = false;
        var box = UiKit.VBox(_shopWindow, 10);
        var title = UiKit.HBox(box, 12);
        _shopTitle = UiKit.Label(title, "상점", WindowTitleFontSize, UiKit.Accent);
        _shopGold = UiKit.Label(title, "골드 -", SubtitleFontSize, LootView.ColorOf(LootView.Gold));
        _shopGold.SizeFlagsHorizontal = Control.SizeFlags.ExpandFill;
        _shopGold.HorizontalAlignment = HorizontalAlignment.Right;

        var tabs = new TabContainer { CustomMinimumSize = new Vector2(0, ShopTabsHeight) };
        box.AddChild(tabs);
        _buyRows = TabPage(tabs, "사기");
        _sellRows = TabPage(tabs, "팔기");

        var bottom = UiKit.HBox(box, 12);
        var hint = UiKit.Label(bottom, "멀어지면 닫힙니다  ·  Esc로 닫기", UiKit.HintFontSize, UiKit.Muted);
        hint.SizeFlagsHorizontal = Control.SizeFlags.ExpandFill;
        UiKit.Button(bottom, "닫기", CloseShop);
    }

    private static VBoxContainer TabPage(TabContainer tabs, string name)
    {
        var scroll = new ScrollContainer { Name = name, HorizontalScrollMode = ScrollContainer.ScrollMode.Disabled };
        tabs.AddChild(scroll);
        var rows = UiKit.VBox(scroll, 6);
        rows.SizeFlagsHorizontal = Control.SizeFlags.ExpandFill;
        return rows;
    }

    public void OpenShop(NpcRow npc, IReadOnlyList<ItemRow> items)
    {
        _shopTitle.Text = npc.Name;
        _shopItems = items;
        _shopWindow.Visible = true;
        _bagWindow.Visible = false;
        _mailWindow.Visible = false;
        RebuildShopRows();
    }

    public void CloseShop()
    {
        if (!_shopWindow.Visible)
        {
            return;
        }

        _shopWindow.Visible = false;
        _world.OnShopClosed();
    }

    /// <summary>골드·가방이 바뀔 때마다 부른다. 창이 닫혀 있으면 값만 기억한다.</summary>
    public void SetShopState(Int64 gold, IReadOnlyList<Packets.ItemStack> bagItems)
    {
        _shopGoldValue = gold;
        _shopBagItems = bagItems;
        if (_shopWindow.Visible)
        {
            RebuildShopRows();
        }
    }

    private void RebuildShopRows()
    {
        _shopGold.Text = _shopGoldValue < 0 ? "골드 -" : $"골드 {_shopGoldValue:N0}";
        Clear(_buyRows);
        foreach (var item in _shopItems)
        {
            var max = Shop.MaxBuyCount(item, Math.Max(0, _shopGoldValue));
            AddTradeRow(_buyRows, item.Id, $"{item.Name}", $"{item.BuyPrice:N0} G", max, "사기",
                count => _world.BuyFromShop(item.Id, count));
        }

        Clear(_sellRows);
        var sellable = 0;
        foreach (var stack in _shopBagItems)
        {
            if (GameData.Instance.ItemTable.Find(stack.TemplateId) is not { SellPrice: > 0 } item)
            {
                continue;
            }

            sellable++;
            AddTradeRow(_sellRows, stack.TemplateId, $"{item.Name} x{stack.Count}", $"개당 {item.SellPrice:N0} G",
                stack.Count, "팔기",
                count => _world.SellToShop(stack.ItemId, count));
        }

        if (sellable == 0)
        {
            UiKit.Label(_sellRows, "팔 수 있는 아이템이 없습니다.", UiKit.TextFontSize, UiKit.Muted);
        }
    }

    /// <param name="max">고를 수 있는 최대 개수. 0 이면 단추를 끈다(골드가 모자람).</param>
    private void AddTradeRow(Control parent, UInt16 type, string name, string price, Int32 max, string action,
        Action<Int32> onTrade)
    {
        var row = UiKit.HBox(parent, 10);
        // 상자는 마우스를 지나 보내므로(Pass) 이름 칸에 툴팁을 단다
        row.MouseFilter = Control.MouseFilterEnum.Stop;
        row.TooltipText = DescribeItem(type);
        ShowTipOnRightClick(row);
        row.AddChild(new ColorRect { CustomMinimumSize = s_shopSwatchSize, Color = LootView.ColorOf(type) });
        var label = UiKit.Label(row, name, EmphasisFontSize);
        label.SizeFlagsHorizontal = Control.SizeFlags.ExpandFill;
        UiKit.Label(row, price, UiKit.TextFontSize, LootView.ColorOf(LootView.Gold));
        var count = new SpinBox
        {
            MinValue = 1,
            MaxValue = Math.Max(1, max),
            Value = 1,
            Editable = max > 0,
            CustomMinimumSize = new Vector2(CountBoxWidth, 0)
        };
        row.AddChild(count);
        var button = UiKit.Button(row, action, () => onTrade((Int32)count.Value));
        button.Disabled = max <= 0;
    }

    private static void Clear(Control parent)
    {
        foreach (var child in parent.GetChildren())
        {
            parent.RemoveChild(child);
            child.QueueFree();
        }
    }
}
