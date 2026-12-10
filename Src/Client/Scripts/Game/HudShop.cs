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
    private PanelContainer shopWindow_ = null!;
    private Label shopTitle_ = null!;
    private Label shopGold_ = null!;
    private VBoxContainer buyRows_ = null!;
    private VBoxContainer sellRows_ = null!;
    private IReadOnlyList<ItemRow> shopItems_ = [];
    private long shopGoldValue_;
    private IReadOnlyList<Packets.ItemStack> shopBag_ = [];

    public bool ShopOpen => shopWindow_.Visible;

    private void BuildShopWindow(Control root)
    {
        shopWindow_ = UiKit.Panel(root, Control.LayoutPreset.CenterRight, new Vector2(-16, 0), new Vector2(460, 0));
        shopWindow_.Visible = false;
        var box = UiKit.VBox(shopWindow_, 10);
        var title = UiKit.HBox(box, 12);
        shopTitle_ = UiKit.Label(title, "상점", 20, UiKit.Accent);
        shopGold_ = UiKit.Label(title, "골드 -", 16, LootView.ColorOf(LootView.Gold));
        shopGold_.SizeFlagsHorizontal = Control.SizeFlags.ExpandFill;
        shopGold_.HorizontalAlignment = HorizontalAlignment.Right;

        var tabs = new TabContainer { CustomMinimumSize = new Vector2(0, 260) };
        box.AddChild(tabs);
        buyRows_ = TabPage(tabs, "사기");
        sellRows_ = TabPage(tabs, "팔기");

        var bottom = UiKit.HBox(box, 12);
        var hint = UiKit.Label(bottom, "멀어지면 닫힙니다  ·  Esc로 닫기", 12, UiKit.Muted);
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
        shopTitle_.Text = npc.Name;
        shopItems_ = items;
        shopWindow_.Visible = true;
        bagWindow_.Visible = false;
        mailWindow_.Visible = false;
        RebuildShopRows();
    }

    public void CloseShop()
    {
        if (!shopWindow_.Visible)
        {
            return;
        }

        shopWindow_.Visible = false;
        world_.OnShopClosed();
    }

    /// <summary>골드·가방이 바뀔 때마다 부른다. 창이 닫혀 있으면 값만 기억한다.</summary>
    public void SetShopState(long gold, IReadOnlyList<Packets.ItemStack> bag)
    {
        shopGoldValue_ = gold;
        shopBag_ = bag;
        if (shopWindow_.Visible)
        {
            RebuildShopRows();
        }
    }

    private void RebuildShopRows()
    {
        shopGold_.Text = shopGoldValue_ < 0 ? "골드 -" : $"골드 {shopGoldValue_:N0}";
        Clear(buyRows_);
        foreach (var item in shopItems_)
        {
            var max = Shop.MaxBuyCount(item, Math.Max(0, shopGoldValue_));
            AddTradeRow(buyRows_, item.Id, $"{item.Name}", $"{item.BuyPrice:N0} G", max, "사기",
                count => world_.BuyFromShop(item.Id, count));
        }

        Clear(sellRows_);
        var sellable = 0;
        foreach (var stack in shopBag_)
        {
            if (GameData.Instance.ItemTable.Find(stack.TemplateId) is not { SellPrice: > 0 } item)
            {
                continue;
            }

            sellable++;
            AddTradeRow(sellRows_, stack.TemplateId, $"{item.Name} x{stack.Count}", $"개당 {item.SellPrice:N0} G", stack.Count, "팔기",
                count => world_.SellToShop(stack.ItemId, count));
        }

        if (sellable == 0)
        {
            UiKit.Label(sellRows_, "팔 수 있는 아이템이 없습니다.", 14, UiKit.Muted);
        }
    }

    /// <param name="max">고를 수 있는 최대 개수. 0 이면 단추를 끈다(골드가 모자람).</param>
    private static void AddTradeRow(Control parent, ushort type, string name, string price, int max, string action, Action<int> onTrade)
    {
        var row = UiKit.HBox(parent, 10);
        row.AddChild(new ColorRect { CustomMinimumSize = new Vector2(18, 18), Color = LootView.ColorOf(type) });
        var label = UiKit.Label(row, name, 15);
        label.SizeFlagsHorizontal = Control.SizeFlags.ExpandFill;
        UiKit.Label(row, price, 14, LootView.ColorOf(LootView.Gold));
        var count = new SpinBox { MinValue = 1, MaxValue = Math.Max(1, max), Value = 1, Editable = max > 0, CustomMinimumSize = new Vector2(80, 0) };
        row.AddChild(count);
        var button = UiKit.Button(row, action, () => onTrade((int)count.Value));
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
