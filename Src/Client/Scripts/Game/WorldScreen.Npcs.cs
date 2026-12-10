using GameClient.Net;
using GameClient.Ui;
using Godot;

namespace GameClient.Game;

/// <summary>
/// NPC(npcs.csv)·상점 창·물약·MP(Docs/npc-shop.html). NPC 는 서버 유닛이 아니라 화면마다 csv 대로 세운다:
/// 상점 판정(거리·품목·골드)은 서버가 하고, 여기서는 보내 봐야 거절될 요청만 미리 거른다.
/// </summary>
public partial class WorldScreen
{
    private const float NpcPickRadius = 3f;
    private const float VillagerSpeed = 4f;
    private const double ShopDemoStepTimeout = 10;

    private readonly List<NpcActor> npcs_ = [];
    private readonly BagState bag_ = new();
    private NpcRow? shopNpc_;      // 열린 상점
    private NpcRow? shopTarget_;   // 클릭해서 걸어가는 중인 상점
    private int myMp_;
    private int myMaxMp_;
    private readonly MpOrder mpOrder_ = new();
    private int bought_;
    private int sold_;
    private long soldGold_;
    private int potionsUsed_;
    private int hpNotifies_;
    private int mpNotifies_;
    private int mpSpent_;   // 기술로 MP 가 줄어든 양(통지 차이로 센다)
    private readonly SortedDictionary<int, int> shopErrors_ = [];

    // --shop-demo 단계: 상점 가기 → 사기 → 기술로 MP 쓰기 → 물약 먹기 → 팔기 → 끝.
    private enum ShopDemoStep { WalkToShop, Buy, SpendMp, Drink, Sell, Done }
    private ShopDemoStep shopDemo_ = ShopDemoStep.WalkToShop;
    private int shopDemoPending_;
    private double shopDemoSince_;

    private void BuildNpcs()
    {
        foreach (var npc in GameData.Instance.NpcTable.All)
        {
            var shop = npc.Role == NpcRole.Shop;
            var view = new CharacterView(main_.Models.Create(npc.Model, CharacterHeight), CharacterHeight,
                shop ? $"{npc.Name}\n[상점] 클릭·F" : npc.Name, shop ? UiKit.Good : UiKit.Muted, mine: false);
            actors_.AddChild(view);
            view.HideHpBar();
            var (x, y) = Shop.PositionOf(npc);
            view.Place(ToWorld(x, y));
            var angle = Mathf.DegToRad(npc.Angle);
            view.FaceTowards(ToWorld(x + Mathf.Cos(angle), y + Mathf.Sin(angle)));
            npcs_.Add(new NpcActor(npc, view, x, y));
        }
    }

    private void UpdateNpcs(float dt)
    {
        foreach (var npc in npcs_)
        {
            npc.Walk(dt, Now, ToWorld);
        }

        if (shopTarget_ is { } target && Shop.InRange(target, x_, y_))
        {
            shopTarget_ = null;
            OpenShop(target);
        }

        // 서버는 사기 때마다 거리를 본다: 멀어지면 닫아 거절될 요청을 막는다.
        if (shopNpc_ is { } open && !Shop.InRange(open, x_, y_, margin: 0))
        {
            CloseShop("상점에서 멀어져 창을 닫았습니다.");
        }
    }

    /// <summary>상점 NPC 를 눌렀으면 true. 범위 밖이면 걸어간 뒤 연다.</summary>
    private bool TryClickNpc(Vector2 screenPosition)
    {
        if (!entered_ || GroundAt(screenPosition) is not { } point)
        {
            return false;
        }

        var (x, y) = point;

        var picked = npcs_.Where(npc => npc.Row.Role == NpcRole.Shop)
            .Select(npc => (npc.Row, Distance: ((npc.X - x) * (npc.X - x)) + ((npc.Y - y) * (npc.Y - y))))
            .Where(pair => pair.Distance <= NpcPickRadius * NpcPickRadius)
            .OrderBy(pair => pair.Distance)
            .Select(pair => (NpcRow?)pair.Row)
            .FirstOrDefault();
        if (picked is not { } npc)
        {
            return false;
        }

        WalkToShop(npc);
        return true;
    }

    /// <summary>F 키: 열려 있으면 닫고, 아니면 상점 거리 안의 가장 가까운 상점 주인 창을 연다.</summary>
    private void InteractShop()
    {
        if (!entered_)
        {
            return;
        }

        if (shopNpc_ is not null)
        {
            CloseShop();
            return;
        }

        var near = npcs_.Where(npc => npc.Row.Role == NpcRole.Shop && Shop.InRange(npc.Row, x_, y_))
            .OrderBy(npc => ((npc.X - x_) * (npc.X - x_)) + ((npc.Y - y_) * (npc.Y - y_)))
            .Select(npc => (NpcRow?)npc.Row)
            .FirstOrDefault();
        if (near is { } npc)
        {
            shopTarget_ = null;
            OpenShop(npc);
        }
        else
        {
            hud_.AddSystemLine("가까이에 상점 주인이 없습니다.");
        }
    }

    private void WalkToShop(NpcRow npc)
    {
        if (Shop.InRange(npc, x_, y_))
        {
            OpenShop(npc);
            return;
        }

        shopTarget_ = npc;
        hud_.AddSystemLine($"{npc.Name}에게 걸어갑니다. (WASD로 멈추기)");
    }

    /// <summary>상점으로 걸어가는 방향. 손으로 움직이면 그만둔다.</summary>
    private Vector2? ShopWalkDirection()
    {
        if (shopTarget_ is not { } target)
        {
            return null;
        }

        if (!UiKit.Typing(GetViewport()) && (Input.IsPhysicalKeyPressed(Key.W) || Input.IsPhysicalKeyPressed(Key.A)
            || Input.IsPhysicalKeyPressed(Key.S) || Input.IsPhysicalKeyPressed(Key.D)))
        {
            shopTarget_ = null;
            return null;
        }

        var (tx, ty) = Shop.PositionOf(target);
        return new Vector2(tx - x_, ty - y_);
    }

    private void OpenShop(NpcRow npc)
    {
        shopNpc_ = npc;
        hud_.OpenShop(npc, Shop.ItemsOf(GameData.Instance, npc.Id));
        RefreshInventory();
    }

    private void CloseShop(string? reason = null)
    {
        if (shopNpc_ is null)
        {
            return;
        }

        shopNpc_ = null;
        hud_.CloseShop();
        if (reason is not null)
        {
            hud_.AddSystemLine(reason);
        }
    }

    /// <summary>Hud 가 상점 창이 닫혔다고 알린다(닫기 단추·Esc).</summary>
    public void OnShopClosed() => shopNpc_ = null;

    // ---- 보내기 ----

    public void BuyFromShop(ushort itemId, int count)
    {
        if (shopNpc_ is not { } npc || myHp_ <= 0 || main_.Link is not { Connected: true } link)
        {
            return;
        }

        link.Send(PacketId.C2ZNpcShopBuy, new Packets.C2ZNpcShopBuy(npc.Id, itemId, count).ToBytes());
        hud_.CountSent();
    }

    public void SellToShop(long itemId, int count)
    {
        if (shopNpc_ is null || main_.Link is not { Connected: true } link)
        {
            return;
        }

        link.Send(PacketId.C2ZNpcShopSell, new Packets.C2ZNpcShopSell(itemId, count).ToBytes());
        hud_.CountSent();
    }

    public void UseItem(long itemId)
    {
        if (main_.Link is not { Connected: true } link)
        {
            return;
        }

        if (myHp_ <= 0)
        {
            hud_.AddSystemLine(ErrorText.Describe((int)ErrorCode.ItemUserDead));
            return;
        }

        link.Send(PacketId.C2ZItemUse, new Packets.C2ZItemUse(itemId).ToBytes());
        hud_.CountSent();
    }

    /// <summary>단축키 5 = HP 물약, 6 = MP 물약. 같은 종류 묶음 중 먼저 생긴 것을 먹는다.</summary>
    private void UsePotion(bool mp)
    {
        var what = mp ? "MP 물약" : "HP 물약";
        if (Shop.PotionFor(GameData.Instance, mp) is not { } type || bag_.FirstOf(type) is not { } stack)
        {
            hud_.AddSystemLine($"가방에 {what}이 없습니다. 마을 상점에서 살 수 있습니다.");
            return;
        }

        UseItem(stack.ItemId);
    }

    /// <summary>MP 가 모자라면 보내지 않는다(서버도 NotEnoughMp 로 거절한다). 기본 공격은 0 이라 늘 통과.</summary>
    private bool HasMpFor(SkillSpec skill, bool manual)
    {
        if (skill.MpCost <= myMp_ || myMaxMp_ <= 0)
        {
            return true;
        }

        if (manual)
        {
            hud_.AddSystemLine($"{skill.Name}: MP가 모자랍니다 (필요 {skill.MpCost}, 지금 {myMp_}). 6으로 MP 물약을 먹을 수 있습니다.");
        }

        return false;
    }

    // ---- 받기 ----

    private void OnHpNotify(Packets.Z2CHpNotify notify)
    {
        hpNotifies_++;
        if (notify.UnitId == myId_)
        {
            if (!OwnHpFilter.Accept(notify.ZoneId, zoneId_))
            {
                return;
            }

            (myHp_, myMaxHp_) = (notify.Hp, notify.MaxHp);
            if (mine_ is not null)
            {
                mine_.DisplayName = MyLabel();
                mine_.SetHp(myHp_, myMaxHp_);
            }

            hud_.SetResources(myHp_, myMaxHp_, myMp_, myMaxMp_);
        }
        else if (others_.TryGetValue(notify.UnitId, out var other))
        {
            other.SetHp(notify.Hp, notify.MaxHp);
        }
    }

    private void OnMpNotify(Packets.Z2CMpNotify notify)
    {
        mpNotifies_++;
        if (!mpOrder_.Accept(notify.ZoneId, notify.Seq))
        {
            return;   // 늦게 닿은 옛 값이나 옛 존 통지
        }

        if (notify.MaxMp == myMaxMp_ && notify.Mp < myMp_)
        {
            mpSpent_ += myMp_ - notify.Mp;
        }

        (myMp_, myMaxMp_) = (notify.Mp, notify.MaxMp);
        hud_.SetResources(myHp_, myMaxHp_, myMp_, myMaxMp_);
        if (mine_ is not null)
        {
            mine_.DisplayName = MyLabel();
        }
    }

    private void OnShopBuyResult(Packets.Z2CNpcShopBuyResult result)
    {
        shopDemoPending_--;
        if (CountShopError(result.ErrorCode))
        {
            hud_.AddSystemLine($"사기 실패: {ErrorText.Describe(result.ErrorCode)}");
            return;
        }

        bought_ += result.Count;
        hud_.AddSystemLine($"{LootView.NameOf(result.TemplateId)} {result.Count}개를 샀습니다.");
    }

    private void OnShopSellResult(Packets.Z2CNpcShopSellResult result)
    {
        shopDemoPending_--;
        if (CountShopError(result.ErrorCode))
        {
            hud_.AddSystemLine($"팔기 실패: {ErrorText.Describe(result.ErrorCode)}");
            return;
        }

        sold_ += result.Count;
        soldGold_ += result.Gold;
        hud_.AddSystemLine($"{result.Count}개를 팔아 {result.Gold:N0} 골드를 받았습니다.");
    }

    private void OnItemUseResult(Packets.Z2CItemUseResult result)
    {
        shopDemoPending_--;
        if (CountShopError(result.ErrorCode))
        {
            hud_.AddSystemLine($"먹기 실패: {ErrorText.Describe(result.ErrorCode)}");
            return;
        }

        potionsUsed_++;
        mine_?.ShowGain(LootView.NameOf(result.TemplateId), LootView.ColorOf(result.TemplateId).Lightened(0.2f));
    }

    private bool CountShopError(int errorCode)
    {
        if (errorCode == 0)
        {
            return false;
        }

        shopErrors_[errorCode] = shopErrors_.GetValueOrDefault(errorCode) + 1;
        return true;
    }

    // ---- 데모 ----

    /// <summary>--shop-demo: 단계마다 결과 패킷을 다 받으면 다음으로 간다. 한 단계가 너무 오래 걸리면 다음으로 넘긴다(요약에 오류가 남는다).</summary>
    private void UpdateShopDemo()
    {
        if (!main_.Options.ShopDemo || !snapshotSeen_ || shopDemo_ == ShopDemoStep.Done)
        {
            return;
        }

        var stuck = Now - shopDemoSince_ > ShopDemoStepTimeout;
        if (shopDemoPending_ > 0 && !stuck)
        {
            return;
        }

        switch (shopDemo_)
        {
            case ShopDemoStep.WalkToShop:
                if (shopNpc_ is not null)
                {
                    NextShopDemoStep(ShopDemoStep.Buy, "데모: 상점에 왔습니다. HP 물약 3개, MP 물약 2개를 삽니다.");
                    BuyDemoPotion(mp: false, 3);
                    BuyDemoPotion(mp: true, 2);
                }
                else if (shopTarget_ is null)
                {
                    var npc = GameData.Instance.NpcTable.All.First(row => row.Role == NpcRole.Shop);
                    shopDemoSince_ = Now;
                    WalkToShop(npc);
                }

                break;

            case ShopDemoStep.Buy:
                var reflect = myClass_.Skills.Select((skill, slot) => skill.IsSelf ? slot : -1).FirstOrDefault(slot => slot >= 0, -1);
                NextShopDemoStep(ShopDemoStep.SpendMp, "데모: 반사 처치(키 4)로 MP를 씁니다.");
                if (reflect >= 0)
                {
                    TryUseSelfSkill(reflect, manual: true);
                }

                break;

            case ShopDemoStep.SpendMp:
                if (mpSpent_ == 0 && !stuck)
                {
                    return;   // 기술의 MP 통지를 기다린다
                }

                NextShopDemoStep(ShopDemoStep.Drink, "데모: HP 물약(5)과 MP 물약(6)을 먹습니다.");
                DrinkDemoPotion(mp: false);
                DrinkDemoPotion(mp: true);
                break;

            case ShopDemoStep.Drink:
                NextShopDemoStep(ShopDemoStep.Sell, "데모: HP 물약 하나를 팝니다.");
                if (Shop.PotionFor(GameData.Instance, mp: false) is { } hpPotion && bag_.FirstOf(hpPotion) is { } stack)
                {
                    shopDemoPending_++;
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
        shopDemo_ = step;
        shopDemoPending_ = 0;
        shopDemoSince_ = Now;
        hud_.AddSystemLine(line);
    }

    private void BuyDemoPotion(bool mp, int count)
    {
        if (Shop.PotionFor(GameData.Instance, mp) is { } type)
        {
            shopDemoPending_++;
            BuyFromShop(type, count);
        }
    }

    private void DrinkDemoPotion(bool mp)
    {
        if (Shop.PotionFor(GameData.Instance, mp) is { } type && bag_.FirstOf(type) is { } stack)
        {
            shopDemoPending_++;
            UseItem(stack.ItemId);
        }
    }

    private string ShopSummary() =>
        $"mp={myMp_}/{myMaxMp_} mpSpent={mpSpent_} mpNotifies={mpNotifies_} hpNotifies={hpNotifies_} npcs={npcs_.Count} " +
        $"shop=bought:{bought_},sold:{sold_},soldGold:{soldGold_},used:{potionsUsed_} " +
        $"shopErrors={string.Join(",", shopErrors_.Select(pair => $"{pair.Key}:{pair.Value}"))} shopDemo={shopDemo_}";

    /// <summary>화면 좌표가 가리키는 바닥(높이 0)의 게임 좌표. 바닥과 나란한 시선이면 null.</summary>
    private (float X, float Y)? GroundAt(Vector2 screenPosition)
    {
        var origin = camera_.ProjectRayOrigin(screenPosition);
        var normal = camera_.ProjectRayNormal(screenPosition);
        if (Mathf.IsZeroApprox(normal.Y))
        {
            return null;
        }

        var ground = origin + (normal * (-origin.Y / normal.Y));
        return (ground.X / WorldScale, -ground.Z / WorldScale);
    }

    /// <summary>마을 사람은 자리 둘레(wander)의 점을 골라 걷고 잠깐 쉰다. 상점 주인·wander 0 은 서 있다.</summary>
    private sealed class NpcActor(NpcRow row, CharacterView view, float x, float y)
    {
        public NpcRow Row { get; } = row;
        public float X { get; private set; } = x;
        public float Y { get; private set; } = y;
        private (float X, float Y) target_ = (x, y);
        private int step_;
        private double restUntil_;
        private bool resting_;

        public void Walk(float dt, double now, Func<float, float, Vector3> toWorld)
        {
            if (Row.Wander <= 0)
            {
                return;
            }

            var to = new Vector2(target_.X - X, target_.Y - Y);
            if (to.Length() < 0.2f)
            {
                if (!resting_)
                {
                    resting_ = true;
                    restUntil_ = now + 2 + (step_ % 3);   // 도착하면 2~4초 쉰다
                }

                if (now < restUntil_)
                {
                    return;
                }

                resting_ = false;
                step_++;
                target_ = Shop.WanderPoint(Row, step_);
                return;
            }

            var move = to.Length() <= VillagerSpeed * dt ? to : to.Normalized() * VillagerSpeed * dt;
            (X, Y) = (X + move.X, Y + move.Y);
            view.MoveTo(toWorld(X, Y));
        }
    }
}
