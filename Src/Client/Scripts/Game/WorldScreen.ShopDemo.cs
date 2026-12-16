using GameClient.Net;

namespace GameClient.Game;

public partial class WorldScreen
{
    private const double ShopDemoStepTimeout = 10;
    private const Int32 DemoHpPotionCount = 3;
    private const Int32 DemoMpPotionCount = 2;

    // --shop-demo 단계: 상점 가기 → 사기 → 기술로 MP 쓰기 → 물약 먹기 → 팔기 → 끝.
    private enum ShopDemoStep { WalkToShop, Buy, SpendMp, Drink, Sell, Done }
    private ShopDemoStep _shopDemo = ShopDemoStep.WalkToShop;
    private Int32 _shopDemoPending;
    private double _shopDemoSince;

    // ---- 데모 ----

    /// <summary>--shop-demo: 단계마다 결과 패킷을 다 받으면 다음으로 간다. 한 단계가 너무 오래 걸리면 다음으로 넘긴다(요약에 오류가 남는다).</summary>
    private void UpdateShopDemo()
    {
        if (!_main.Options.IsShopDemoEnabled || !_hasSnapshot || _shopDemo == ShopDemoStep.Done)
        {
            return;
        }

        var isStuck = Now - _shopDemoSince > ShopDemoStepTimeout;
        if (_shopDemoPending > 0 && !isStuck)
        {
            return;
        }

        switch (_shopDemo)
        {
            case ShopDemoStep.WalkToShop:
                if (_shopNpc is not null)
                {
                    NextShopDemoStep(ShopDemoStep.Buy, "데모: 상점에 왔습니다. HP 물약 3개, MP 물약 2개를 삽니다.");
                    BuyDemoPotion(isMpPotion: false, DemoHpPotionCount);
                    BuyDemoPotion(isMpPotion: true, DemoMpPotionCount);
                }
                else if (_shopTarget is null)
                {
                    var npc = GameData.Instance.NpcTable.All.First(row => row.Role == NpcRole.Shop);
                    _shopDemoSince = Now;
                    WalkToShop(npc);
                }

                break;

            case ShopDemoStep.Buy:
                var reflect = _myClass.Skills.Select((skill, slot) => skill.IsSelf ? slot : -1)
                    .FirstOrDefault(slot => slot >= 0, -1);
                NextShopDemoStep(ShopDemoStep.SpendMp, "데모: 반사 처치(키 4)로 MP를 씁니다.");
                if (reflect >= 0)
                {
                    TryUseSelfSkill(reflect, isManual: true);
                }

                break;

            case ShopDemoStep.SpendMp:
                if (_mpSpent == 0 && !isStuck)
                {
                    // 기술의 MP 통지를 기다린다
                    return;
                }

                NextShopDemoStep(ShopDemoStep.Drink, "데모: HP 물약(5)과 MP 물약(6)을 먹습니다.");
                DrinkDemoPotion(isMpPotion: false);
                DrinkDemoPotion(isMpPotion: true);
                break;

            case ShopDemoStep.Drink:
                NextShopDemoStep(ShopDemoStep.Sell, "데모: HP 물약 하나를 팝니다.");
                if (Shop.PotionFor(GameData.Instance, isMpPotion: false) is { } hpPotion
                    && _bag.FirstOf(hpPotion) is { } stack)
                {
                    _shopDemoPending++;
                    SellToShop(stack.ItemId, 1);
                }

                break;

            case ShopDemoStep.Sell:
                NextShopDemoStep(ShopDemoStep.Done, "데모: 끝났습니다.");
                Main.Log($"상점 데모 끝 {ShopSummary()}");
                break;
        }
    }

    private void NextShopDemoStep(ShopDemoStep step, string line)
    {
        _shopDemo = step;
        _shopDemoPending = 0;
        _shopDemoSince = Now;
        _hud.AddSystemLine(line);
    }

    private void BuyDemoPotion(bool isMpPotion, Int32 count)
    {
        if (Shop.PotionFor(GameData.Instance, isMpPotion) is { } type)
        {
            _shopDemoPending++;
            BuyFromShop(type, count);
        }
    }

    private void DrinkDemoPotion(bool isMpPotion)
    {
        if (Shop.PotionFor(GameData.Instance, isMpPotion) is { } type && _bag.FirstOf(type) is { } stack)
        {
            _shopDemoPending++;
            UseItem(stack.ItemId);
        }
    }

    private string ShopSummary() =>
        $"mp={_myMp}/{_myMaxMp} mpSpent={_mpSpent} mpNotifies={_mpNotifies} hpNotifies={_hpNotifies} " +
        $"npcs={_npcs.Count} " +
        $"shop=bought:{_bought},sold:{_sold},soldGold:{_soldGold},used:{_potionsUsed} " +
        $"shopErrors={string.Join(",", _shopErrors.Select(pair => $"{pair.Key}:{pair.Value}"))} shopDemo={_shopDemo}";
}
