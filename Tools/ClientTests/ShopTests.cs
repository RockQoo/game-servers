using GameClient.Net;

namespace ClientTests;

// 상점·물약·가방 태스크 적용(Docs/npc-shop.html). 판정은 서버가 하고, 여기 값은 화면과 미리 거르기에만 쓴다.
[TestClass]
public sealed class ShopTests
{
    private static readonly GameData Data = GameData.Read(file => CsvTable.Load(Path.Combine(GameDataSnapshotTests.FindDataDir(), file)));

    private static Packets.TaskRecord Task(ushort kind, Packets.ItemStack next, Packets.ItemStack prev) =>
        new(kind, [.. next.ToBytes(), .. prev.ToBytes()]);

    [TestMethod]
    public void BagAppliesAddCountAndDeleteTasks()
    {
        var bag = new BagState();
        bag.Reset([new Packets.ItemStack(10, 1, 3)]);
        Assert.AreEqual(3, bag.CountOf(1));

        var potion = new Packets.ItemStack(11, 4, 2);
        Assert.IsTrue(bag.TryApply(Task(TaskKinds.ItemAdd, potion, Packets.ItemStack.Empty), out var added, out var removed));
        Assert.AreEqual((potion, false), (added, removed));

        Assert.IsTrue(bag.TryApply(Task(TaskKinds.ItemCount, potion with { Count = 1 }, potion), out _, out removed));
        Assert.IsFalse(removed);
        Assert.AreEqual(1, bag.CountOf(4));
        Assert.AreEqual(potion with { Count = 1 }, bag.FirstOf(4));

        // 다 먹거나 다 팔면 묶음이 지워진다(New 는 빈 값, Prev 가 지운 묶음).
        Assert.IsTrue(bag.TryApply(Task(TaskKinds.ItemDel, Packets.ItemStack.Empty, potion with { Count = 1 }), out var gone, out removed));
        Assert.IsTrue(removed);
        Assert.AreEqual(11L, gone.ItemId);
        Assert.AreEqual(0, bag.CountOf(4));
        Assert.IsNull(bag.FirstOf(4));
        Assert.AreEqual(1, bag.StackCount);
        Assert.AreEqual("1:3/1", bag.Describe());

        Assert.IsFalse(bag.TryApply(new Packets.TaskRecord(TaskKinds.LevelUpdate, []), out _, out _), "가방 태스크가 아니다");
        Assert.AreEqual("0303", $"{TaskKinds.ItemDel:X4}", "서버 ETaskType::ItemDel 과 같은 값");
    }

    [TestMethod]
    public void ShipShopSellsBothPotionsAtTheirBuyPrice()
    {
        var shop = Data.NpcTable.All.Single(npc => npc.Role == NpcRole.Shop);
        Assert.AreEqual(1u, shop.Zone, "상점은 마을(입장 존)에 있다");
        var items = Shop.ItemsOf(Data, shop.Id);
        CollectionAssert.AreEqual(new ushort[] { 4, 5 }, items.Select(item => item.Id).ToArray());
        Assert.IsTrue(items.All(item => Shop.IsPotion(item) && item.BuyPrice > item.SellPrice));
        Assert.IsEmpty(Shop.ItemsOf(Data, 2), "마을 사람은 팔지 않는다");
    }

    [TestMethod]
    public void BuyCountIsCappedByGoldAndTheServerLimit()
    {
        var hp = Data.ItemTable.Find(4)!.Value;
        Assert.AreEqual(0, Shop.MaxBuyCount(hp, hp.BuyPrice - 1));
        Assert.AreEqual(2, Shop.MaxBuyCount(hp, (hp.BuyPrice * 2) + 1));
        Assert.AreEqual(Npc.MaxShopBuyCount, Shop.MaxBuyCount(hp, long.MaxValue));
        Assert.AreEqual(0, Shop.MaxBuyCount(Data.ItemTable.Find(1)!.Value, 1000), "재료는 상점이 팔지 않는다(buy_price 0)");
    }

    [TestMethod]
    public void PotionKeysPickTheHpAndMpPotions()
    {
        Assert.AreEqual((ushort)4, Shop.PotionFor(Data, mp: false));
        Assert.AreEqual((ushort)5, Shop.PotionFor(Data, mp: true));
    }

    [TestMethod]
    public void ShopRangeIsMeasuredFromTheZoneCorner()
    {
        GameData.Load(GameDataSnapshotTests.FindDataDir());
        var shop = Data.NpcTable.Find(1)!.Value;
        var (x, y) = Shop.PositionOf(shop);
        Assert.AreEqual(ZoneLayout.MinXOf(1) + shop.X, x);
        Assert.IsTrue(Shop.InRange(shop, x + Npc.ShopRange - 2, y));
        Assert.IsFalse(Shop.InRange(shop, x + Npc.ShopRange - 0.5f, y), "보낼 때는 조금 안쪽만");
        Assert.IsTrue(Shop.InRange(shop, x + Npc.ShopRange - 0.5f, y, margin: 0), "닫을 때는 서버 거리 그대로");
    }

    [TestMethod]
    public void VillagersWanderInsideTheirRadiusTheSameWayOnEveryScreen()
    {
        GameData.Load(GameDataSnapshotTests.FindDataDir());
        var villager = Data.NpcTable.All.First(npc => npc.Wander > 0);
        var (cx, cy) = Shop.PositionOf(villager);
        for (var step = 0; step < 50; step++)
        {
            var (x, y) = Shop.WanderPoint(villager, step);
            Assert.IsTrue(MathF.Sqrt(((x - cx) * (x - cx)) + ((y - cy) * (y - cy))) <= villager.Wander + 0.001f);
            Assert.AreEqual((x, y), Shop.WanderPoint(villager, step));
        }

        var guard = Data.NpcTable.All.First(npc => npc.Wander == 0);
        Assert.AreEqual(Shop.PositionOf(guard), Shop.WanderPoint(guard, 3), "wander 0 은 제자리");
    }

    [TestMethod]
    public void ShopErrorsHaveKoreanText()
    {
        Assert.AreEqual("상점 주인과 너무 멉니다", ErrorText.Describe((int)ErrorCode.NpcTooFar));
        Assert.AreEqual("쓰러진 동안은 먹을 수 없습니다", ErrorText.Describe((int)ErrorCode.ItemUserDead));
        Assert.AreEqual("이미 가득 차 있습니다", ErrorText.Describe((int)ErrorCode.ItemNoEffect));
        Assert.AreEqual("골드가 모자랍니다", ErrorText.Describe((int)ErrorCode.NotEnoughCurrency));
    }

    // 상점·물약 결과로 올 수 있는 서버 내부 실패도 "알 수 없는 오류"가 아니라 문구가 있다.
    [TestMethod]
    public void ServerFailuresHaveKoreanText()
    {
        Assert.AreEqual("서버 처리 중 오류가 나서 되돌렸습니다", ErrorText.Describe((int)ErrorCode.RequestAborted));
        Assert.AreEqual("서버가 결과를 만들지 못해 되돌렸습니다", ErrorText.Describe((int)ErrorCode.TaskWriteFailed));
        Assert.AreEqual("서버가 결과를 저장하지 못했습니다. 다시 접속하면 저장된 값으로 맞춰집니다", ErrorText.Describe((int)ErrorCode.TaskSendFailed));
    }
}
