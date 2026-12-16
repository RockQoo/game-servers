using GameClient.Net;
using GameClient.Ui;
using Godot;

namespace GameClient.Game;

/// <summary>
/// 아이템·기술 칸 설명. 마우스를 올리면 Godot 기본 툴팁(TooltipText), 우클릭하면 같은 글을 마우스 자리에 띄운다.
/// 우클릭에 "사용" 같은 동작은 붙이지 않는다: 실수로 물약을 먹지 않게.
/// </summary>
public partial class Hud
{
    // 마우스 끝에서 이만큼 비켜 띄운다(커서에 가리지 않게)
    private static readonly Vector2 s_tipOffset = new(16, 16);

    private PanelContainer? _tip;
    private Label? _tipLabel;

    /// <summary>아이템 이름과 짧은 설명(items.csv: 종류, 효과, 파는 값).</summary>
    public static string DescribeItem(UInt16 templateId)
    {
        if (GameData.Instance.ItemTable.Find(templateId) is not { } item)
        {
            return LootView.NameOf(templateId);
        }

        var lines = new List<string>
        {
            $"{item.Name} ({(item.ItemType == ItemType.Potion ? "물약" : "재료")})",
        };
        var effects = new List<string>();
        if (item.Hp > 0)
        {
            effects.Add($"HP {item.Hp} 회복");
        }

        if (item.Mp > 0)
        {
            effects.Add($"MP {item.Mp} 회복");
        }

        lines.Add(effects.Count > 0 ? string.Join(" · ", effects) : "상점에 팔 수 있는 재료");
        lines.Add($"파는 값 {item.SellPrice:N0} G" + (item.BuyPrice > 0 ? $" · 사는 값 {item.BuyPrice:N0} G" : string.Empty));
        return string.Join("\n", lines);
    }

    /// <summary>우클릭하면 그 칸의 TooltipText 를 띄우고, 칸을 벗어나면 닫는다.</summary>
    private void ShowTipOnRightClick(Control control)
    {
        control.GuiInput += @event =>
        {
            if (@event is InputEventMouseButton { Pressed: true, ButtonIndex: MouseButton.Right })
            {
                ShowTip(control.TooltipText);
                control.AcceptEvent();
            }
        };
        control.MouseExited += HideTip;
    }

    private void ShowTip(string text)
    {
        if (text.Length == 0)
        {
            return;
        }

        if (_tip is null)
        {
            _tip = new PanelContainer { MouseFilter = Control.MouseFilterEnum.Ignore, Theme = _main.Theme };
            _tipLabel = UiKit.Label(_tip, string.Empty, UiKit.TextFontSize);
            AddChild(_tip);
        }

        _tipLabel!.Text = text;
        _tip.ResetSize();
        // 화면 아래(퀵슬롯)에서 열어도 잘리지 않게 화면 안으로 민다
        var screen = _tip.GetViewportRect().Size;
        var at = _tip.GetViewport().GetMousePosition() + s_tipOffset;
        _tip.Position = new Vector2(Math.Clamp(at.X, 0, Math.Max(0, screen.X - _tip.Size.X)),
            Math.Clamp(at.Y, 0, Math.Max(0, screen.Y - _tip.Size.Y)));
        _tip.Visible = true;
    }

    private void HideTip()
    {
        if (_tip is not null)
        {
            _tip.Visible = false;
        }
    }
}
