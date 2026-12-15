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
    private const Int32 DemoHpPotionCount = 3;
    private const Int32 DemoMpPotionCount = 2;
    private const float VillagerArriveDistance = 0.2f;
    // 도착하면 2~4초 쉰다
    private const Int32 VillagerMinRestSeconds = 2;
    private const Int32 VillagerRestVariants = 3;

    private readonly List<NpcActor> _npcs = [];
    private readonly BagState _bag = new();
    // 열린 상점
    private NpcRow? _shopNpc;
    // 클릭해서 걸어가는 중인 상점
    private NpcRow? _shopTarget;
    private Int32 _myMp;
    private Int32 _myMaxMp;
    private readonly MpOrder _mpOrder = new();
    private Int32 _bought;
    private Int32 _sold;
    private Int64 _soldGold;
    private Int32 _potionsUsed;
    private Int32 _hpNotifies;
    private Int32 _mpNotifies;
    // 기술로 MP 가 줄어든 양(통지 차이로 센다)
    private Int32 _mpSpent;
    private readonly SortedDictionary<Int32, Int32> _shopErrors = [];

    // --shop-demo 단계: 상점 가기 → 사기 → 기술로 MP 쓰기 → 물약 먹기 → 팔기 → 끝.
    private enum ShopDemoStep { WalkToShop, Buy, SpendMp, Drink, Sell, Done }
    private ShopDemoStep _shopDemo = ShopDemoStep.WalkToShop;
    private Int32 _shopDemoPending;
    private double _shopDemoSince;

    private void BuildNpcs()
    {
        foreach (var npc in GameData.Instance.NpcTable.All)
        {
            var isShop = npc.Role == NpcRole.Shop;
            var view = new CharacterView(_main.Models.Create(npc.Model, CharacterHeight), CharacterHeight,
                isShop ? $"{npc.Name}\n[상점] 클릭·F" : npc.Name, isShop ? UiKit.Good : UiKit.Muted, isMine: false);
            _actors.AddChild(view);
            view.HideHpBar();
            var (x, y) = Shop.PositionOf(npc);
            view.Place(ToWorld(x, y));
            var angle = Mathf.DegToRad(npc.Angle);
            view.FaceTowards(ToWorld(x + Mathf.Cos(angle), y + Mathf.Sin(angle)));
            _npcs.Add(new NpcActor(npc, view, x, y));
        }
    }

    private void UpdateNpcs(float dt)
    {
        foreach (var npc in _npcs)
        {
            npc.Walk(dt, Now, ToWorld);
        }

        if (_shopTarget is { } target && Shop.IsInRange(target, _x, _y))
        {
            _shopTarget = null;
            OpenShop(target);
        }

        // 서버는 사기 때마다 거리를 본다: 멀어지면 닫아 거절될 요청을 막는다.
        if (_shopNpc is { } open && !Shop.IsInRange(open, _x, _y, margin: 0))
        {
            CloseShop("상점에서 멀어져 창을 닫았습니다.");
        }
    }

    /// <summary>상점 NPC 를 눌렀으면 true. 범위 밖이면 걸어간 뒤 연다.</summary>
    private bool TryClickNpc(Vector2 screenPosition)
    {
        if (!_hasEntered || GroundAt(screenPosition) is not { } point)
        {
            return false;
        }

        var (x, y) = point;

        var picked = _npcs.Where(npc => npc.Row.Role == NpcRole.Shop)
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
        if (!_hasEntered)
        {
            return;
        }

        if (_shopNpc is not null)
        {
            CloseShop();
            return;
        }

        var near = _npcs.Where(npc => npc.Row.Role == NpcRole.Shop && Shop.IsInRange(npc.Row, _x, _y))
            .OrderBy(npc => ((npc.X - _x) * (npc.X - _x)) + ((npc.Y - _y) * (npc.Y - _y)))
            .Select(npc => (NpcRow?)npc.Row)
            .FirstOrDefault();
        if (near is { } npc)
        {
            _shopTarget = null;
            OpenShop(npc);
        }
        else
        {
            _hud.AddSystemLine("가까이에 상점 주인이 없습니다.");
        }
    }

    private void WalkToShop(NpcRow npc)
    {
        if (Shop.IsInRange(npc, _x, _y))
        {
            OpenShop(npc);
            return;
        }

        _shopTarget = npc;
        _hud.AddSystemLine($"{npc.Name}에게 걸어갑니다. (WASD로 멈추기)");
    }

    /// <summary>상점으로 걸어가는 방향. 손으로 움직이면 그만둔다.</summary>
    private Vector2? ShopWalkDirection()
    {
        if (_shopTarget is not { } target)
        {
            return null;
        }

        if (!UiKit.IsTyping(GetViewport()) && (Input.IsPhysicalKeyPressed(Key.W) || Input.IsPhysicalKeyPressed(Key.A)
            || Input.IsPhysicalKeyPressed(Key.S) || Input.IsPhysicalKeyPressed(Key.D)))
        {
            _shopTarget = null;
            return null;
        }

        var (tx, ty) = Shop.PositionOf(target);
        return new Vector2(tx - _x, ty - _y);
    }

    private void OpenShop(NpcRow npc)
    {
        _shopNpc = npc;
        _hud.OpenShop(npc, Shop.ItemsOf(GameData.Instance, npc.Id));
        RefreshInventory();
    }

    private void CloseShop(string? reason = null)
    {
        if (_shopNpc is null)
        {
            return;
        }

        _shopNpc = null;
        _hud.CloseShop();
        if (reason is not null)
        {
            _hud.AddSystemLine(reason);
        }
    }

    /// <summary>Hud 가 상점 창이 닫혔다고 알린다(닫기 단추·Esc).</summary>
    public void OnShopClosed() => _shopNpc = null;

    // ---- 보내기 ----

    public void BuyFromShop(UInt16 itemId, Int32 count)
    {
        if (_shopNpc is not { } npc || _myHp <= 0 || _main.Link is not { IsConnected: true } link)
        {
            return;
        }

        link.Send(PacketId.C2ZNpcShopBuy, new Packets.C2ZNpcShopBuy(npc.Id, itemId, count).ToBytes());
        _hud.CountSent();
    }

    public void SellToShop(Int64 itemId, Int32 count)
    {
        if (_shopNpc is null || _main.Link is not { IsConnected: true } link)
        {
            return;
        }

        link.Send(PacketId.C2ZNpcShopSell, new Packets.C2ZNpcShopSell(itemId, count).ToBytes());
        _hud.CountSent();
    }

    public void UseItem(Int64 itemId)
    {
        if (_main.Link is not { IsConnected: true } link)
        {
            return;
        }

        if (_myHp <= 0)
        {
            _hud.AddSystemLine(ErrorText.Describe((Int32)ErrorCode.ItemUserDead));
            return;
        }

        link.Send(PacketId.C2ZItemUse, new Packets.C2ZItemUse(itemId).ToBytes());
        _hud.CountSent();
    }

    /// <summary>단축키 5 = HP 물약, 6 = MP 물약. 같은 종류 묶음 중 먼저 생긴 것을 먹는다.</summary>
    private void UsePotion(bool isMpPotion)
    {
        var what = isMpPotion ? "MP 물약" : "HP 물약";
        if (Shop.PotionFor(GameData.Instance, isMpPotion) is not { } type || _bag.FirstOf(type) is not { } stack)
        {
            _hud.AddSystemLine($"가방에 {what}이 없습니다. 마을 상점에서 살 수 있습니다.");
            return;
        }

        UseItem(stack.ItemId);
    }

    /// <summary>MP 가 모자라면 보내지 않는다(서버도 NotEnoughMp 로 거절한다). 기본 공격은 0 이라 늘 통과.</summary>
    private bool HasMpFor(SkillSpec skill, bool isManual)
    {
        if (skill.MpCost <= _myMp || _myMaxMp <= 0)
        {
            return true;
        }

        if (isManual)
        {
            _hud.AddSystemLine($"{skill.Name}: MP가 모자랍니다 (필요 {skill.MpCost}, 지금 {_myMp}). 6으로 MP 물약을 먹을 수 있습니다.");
        }

        return false;
    }

    // ---- 받기 ----

    private void OnHpNotify(Packets.Z2CHpNotify notify)
    {
        _hpNotifies++;
        if (notify.UnitId == _myId)
        {
            if (!OwnHpFilter.ShouldAccept(notify.ZoneId, _zoneId))
            {
                return;
            }

            (_myHp, _myMaxHp) = (notify.Hp, notify.MaxHp);
            if (_mine is not null)
            {
                _mine.DisplayName = MyLabel();
                _mine.SetHp(_myHp, _myMaxHp);
            }

            _hud.SetResources(_myHp, _myMaxHp, _myMp, _myMaxMp);
        }
        else if (_others.TryGetValue(notify.UnitId, out var other))
        {
            other.SetHp(notify.Hp, notify.MaxHp);
        }
    }

    private void OnMpNotify(Packets.Z2CMpNotify notify)
    {
        _mpNotifies++;
        if (!_mpOrder.Accept(notify.ZoneId, notify.Seq))
        {
            // 늦게 닿은 옛 값이나 옛 존 통지
            return;
        }

        if (notify.MaxMp == _myMaxMp && notify.Mp < _myMp)
        {
            _mpSpent += _myMp - notify.Mp;
        }

        (_myMp, _myMaxMp) = (notify.Mp, notify.MaxMp);
        _hud.SetResources(_myHp, _myMaxHp, _myMp, _myMaxMp);
        if (_mine is not null)
        {
            _mine.DisplayName = MyLabel();
        }
    }

    private void OnShopBuyResult(Packets.Z2CNpcShopBuyResult result)
    {
        _shopDemoPending--;
        if (CountShopError(result.ErrorCode))
        {
            _hud.AddSystemLine($"사기 실패: {ErrorText.Describe(result.ErrorCode)}");
            return;
        }

        _bought += result.Count;
        _hud.AddSystemLine($"{LootView.NameOf(result.TemplateId)} {result.Count}개를 샀습니다.");
    }

    private void OnShopSellResult(Packets.Z2CNpcShopSellResult result)
    {
        _shopDemoPending--;
        if (CountShopError(result.ErrorCode))
        {
            _hud.AddSystemLine($"팔기 실패: {ErrorText.Describe(result.ErrorCode)}");
            return;
        }

        _sold += result.Count;
        _soldGold += result.Gold;
        _hud.AddSystemLine($"{result.Count}개를 팔아 {result.Gold:N0} 골드를 받았습니다.");
    }

    private void OnItemUseResult(Packets.Z2CItemUseResult result)
    {
        _shopDemoPending--;
        if (CountShopError(result.ErrorCode))
        {
            _hud.AddSystemLine($"먹기 실패: {ErrorText.Describe(result.ErrorCode)}");
            return;
        }

        _potionsUsed++;
        _mine?.ShowGain(LootView.NameOf(result.TemplateId),
            LootView.ColorOf(result.TemplateId).Lightened(GainColorLighten));
    }

    private bool CountShopError(Int32 errorCode)
    {
        if (errorCode == 0)
        {
            return false;
        }

        _shopErrors[errorCode] = _shopErrors.GetValueOrDefault(errorCode) + 1;
        return true;
    }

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

    /// <summary>화면 좌표가 가리키는 바닥(높이 0)의 게임 좌표. 바닥과 나란한 시선이면 null.</summary>
    private (float X, float Y)? GroundAt(Vector2 screenPosition)
    {
        var origin = _camera.ProjectRayOrigin(screenPosition);
        var normal = _camera.ProjectRayNormal(screenPosition);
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
        private (float X, float Y) _target = (x, y);
        private Int32 _step;
        private double _restUntil;
        private bool _isResting;

        public void Walk(float dt, double now, Func<float, float, Vector3> toWorld)
        {
            if (Row.Wander <= 0)
            {
                return;
            }

            var to = new Vector2(_target.X - X, _target.Y - Y);
            if (to.Length() < VillagerArriveDistance)
            {
                if (!_isResting)
                {
                    _isResting = true;
                    _restUntil = now + VillagerMinRestSeconds + (_step % VillagerRestVariants);
                }

                if (now < _restUntil)
                {
                    return;
                }

                _isResting = false;
                _step++;
                _target = Shop.WanderPoint(Row, _step);
                return;
            }

            var move = to.Length() <= VillagerSpeed * dt ? to : to.Normalized() * VillagerSpeed * dt;
            (X, Y) = (X + move.X, Y + move.Y);
            view.MoveTo(toWorld(X, Y));
        }
    }
}
