using GameClient.Net;

namespace ClientTests;

// 표는 생성 전 손 코드에서 옮겨 적은 값이다: yml 을 고쳐 바뀌면 와이어·DB 의 옛 값과 어긋나 실패한다(일부러 바꿨으면 표도 고친다).
// 서버 쪽은 ZoneTests CodeGenSnapshotTest.cpp.
[TestClass]
public sealed class CodeGenSnapshotTests
{
    private static void AssertEnum<T>(Type underlying, params (string Name, Int64 Value)[] expectedMembers)
        where T : struct, Enum
    {
        Assert.AreEqual(underlying, Enum.GetUnderlyingType(typeof(T)), $"{typeof(T).Name} 밑 타입");
        var actualMembers = Enum.GetNames<T>().Select(name => (name, Convert.ToInt64(Enum.Parse<T>(name)))).ToList();
        CollectionAssert.AreEquivalent(expectedMembers.ToList(), actualMembers, $"{typeof(T).Name} 이름·값");
    }

    [TestMethod]
    public void PacketIdKeepsClientBandValues()
    {
        // C2ZMailBuy(6)는 생성 전 C# 에 없었다(서버에만 있던 값).
        AssertEnum<PacketId>(typeof(UInt16),
            ("C2ZEcho", 1), ("C2ZChat", 2), ("C2ZMove", 3), ("C2ZMailAdd", 4), ("C2ZMailDel", 5), ("C2ZMailBuy", 6),
            ("C2ZAttack", 7), ("C2ZPickup", 8), ("C2ZBotState", 9),
            ("C2ZNpcShopBuy", 10), ("C2ZNpcShopSell", 11), ("C2ZItemUse", 12), ("C2ZDodge", 13),
            ("Z2CEcho", 1001), ("Z2CChatNotify", 1002), ("Z2CMoveNotify", 1003), ("Z2CEnterZoneNotify", 1004),
            ("Z2CTaskResult", 1007),
            ("Z2CUnitAppear", 1008), ("Z2CUnitDisappear", 1009), ("Z2CAttackNotify", 1010), ("Z2CAttackRejected", 1011),
            ("Z2CRespawnNotify", 1012),
            ("Z2CPlayerSnapshot", 1013), ("Z2CSkillNotify", 1014), ("Z2CLevelUpNotify", 1015), ("Z2CMoveCorrect", 1016),
            ("Z2CBotStateNotify", 1017), ("Z2CHpNotify", 1018), ("Z2CMpNotify", 1019),
            ("Z2CNpcShopBuyResult", 1020), ("Z2CNpcShopSellResult", 1021), ("Z2CItemUseResult", 1022),
            ("C2WLogin", 2001), ("C2WPing", 2002), ("C2WOfflineStart", 2003), ("C2WOfflineLogin", 2004),
            ("C2WDevBotProof", 2005),
            ("W2CLogin", 3002), ("W2COfflineStart", 3003));
    }

    [TestMethod]
    public void WireEnumsKeepValuesAndSizes()
    {
        AssertEnum<UnitKind>(typeof(Byte), ("Player", 0), ("Monster", 1), ("Loot", 2));
        AssertEnum<ItemType>(typeof(Byte), ("None", 0), ("Material", 1), ("Potion", 2));
        AssertEnum<CurrencyType>(typeof(Byte), ("None", 0), ("Gold", 1));
        AssertEnum<CharacterClass>(typeof(Byte), ("None", 0), ("Knight", 1), ("Mage", 2), ("Archer", 3));
        AssertEnum<SkillShape>(typeof(Byte), ("Single", 0), ("Circle", 1), ("Fan", 2), ("Line", 3), ("Self", 4),
            ("Chain", 5));
        AssertEnum<SkillMove>(typeof(Byte), ("None", 0), ("Lunge", 1), ("Charge", 2), ("Blink", 3));
        AssertEnum<SkillEffect>(typeof(Byte), ("None", 0), ("ReflectKill", 1));
        AssertEnum<SkillPhase>(typeof(Byte), ("CastStart", 0), ("CastCancel", 1), ("Launch", 2), ("EffectStart", 3),
            ("Swing", 4), ("Move", 5));
        AssertEnum<BotKind>(typeof(Byte), ("None", 0), ("Offline", 1), ("Dev", 2));
        AssertEnum<BotState>(typeof(Byte), ("None", 0), ("Dead", 1), ("Resting", 2), ("Looting", 3), ("Hunting", 4),
            ("Moving", 5));
        AssertEnum<AttackReject>(typeof(Byte),
            ("UnknownSkill", 1), ("AttackerDead", 2), ("NoTarget", 3), ("TargetDead", 4), ("OutOfRange", 5),
            ("Cooldown", 6), ("Casting", 7), ("NotEnoughMp", 8), ("BadAim", 9));
    }

    [TestMethod]
    public void ErrorCodeMatchesServer()
    {
        AssertEnum<ErrorCode>(typeof(Int32),
            ("Success", 0), ("InvalidPayload", 1), ("RequestAborted", 2), ("TaskWriteFailed", 3), ("TaskSendFailed", 4),
            ("MailNotFound", 100), ("MailAlreadyExists", 101), ("MailBoxFull", 103), ("MailTextTooLong", 104),
            ("MailInvalidDuration", 105), ("MailPriceMismatch", 106), ("MailInvalidText", 107),
            ("NotEnoughCurrency", 200), ("UnknownCurrencyType", 201), ("InvalidCurrencyAmount", 202),
            ("CurrencyOverflow", 203),
            ("LoginInvalidInput", 300), ("LoginWrongPassword", 301), ("LoginDbFailure", 302),
            ("LoginAlreadyAuthenticated", 303),
            ("LoginNoZoneAvailable", 304), ("LoginInProgress", 305), ("LoginPreviousSessionClosing", 306),
            ("LoginClassRequired", 307),
            ("LoginOfflineTokenInvalid", 308),
            ("BagFull", 400), ("ItemNotFound", 401), ("UnknownItemType", 402), ("InvalidItemCount", 403),
            ("ItemNotUsable", 404), ("ItemUserDead", 405), ("ItemNotSellable", 406), ("ItemNoEffect", 407),
            ("LootNotFound", 500), ("LootTooFar", 501), ("LootAlreadyTaken", 502), ("ZoneTransferInProgress", 503),
            ("LootPickerDead", 504),
            ("InvalidExpAmount", 600),
            ("OfflineNotInZone", 700), ("OfflineBotServerDown", 701), ("OfflineInvalidPath", 702),
            ("OfflineInvalidSkill", 703),
            ("OfflineAlreadyBot", 704), ("OfflineAlreadyStarted", 705),
            ("NpcNotFound", 800), ("NpcTooFar", 801), ("ShopItemNotSold", 802));
        AssertConst<Int32>(typeof(ErrorText), nameof(ErrorText.ClassRequired), 307);
        Assert.AreEqual("비밀번호가 다릅니다", ErrorText.Describe(301));
        Assert.AreEqual("알 수 없는 오류(999)", ErrorText.Describe(999));
    }

    // 리플렉션으로 본다: 상수 비교는 컴파일 때 접혀 분석기가 "늘 참"이라 한다. 타입까지 같아야 통과.
    private static void AssertConst<T>(Type owner, string name, T expected)
    {
        var field = owner.GetField(name) ?? throw new AssertFailedException($"{owner.Name}.{name} 이 없다");
        Assert.IsTrue(field.IsLiteral, $"{owner.Name}.{name} 은 const 여야 한다");
        Assert.AreEqual(typeof(T), field.FieldType, $"{owner.Name}.{name} 타입");
        Assert.AreEqual(expected, (T)field.GetRawConstantValue()!, $"{owner.Name}.{name} 값");
    }

    [TestMethod]
    public void TaskKindsAndConstantsKeepValues()
    {
        AssertConst<UInt16>(typeof(TaskKinds), nameof(TaskKinds.MailAdd), 0x0101);
        AssertConst<UInt16>(typeof(TaskKinds), nameof(TaskKinds.MailDel), 0x0102);
        AssertConst<UInt16>(typeof(TaskKinds), nameof(TaskKinds.CurrencyUpdate), 0x0201);
        AssertConst<UInt16>(typeof(TaskKinds), nameof(TaskKinds.ItemAdd), 0x0301);
        AssertConst<UInt16>(typeof(TaskKinds), nameof(TaskKinds.ItemCount), 0x0302);
        AssertConst<UInt16>(typeof(TaskKinds), nameof(TaskKinds.LevelUpdate), 0x0401);

        AssertConst<Int32>(typeof(Packets), nameof(Packets.MaxChatBytes), 256);
        AssertConst<Int32>(typeof(ContentLimit), nameof(ContentLimit.MaxBagSlots), 20);
        AssertConst<float>(typeof(Pickup), nameof(Pickup.Range), 3f);
        AssertConst<float>(typeof(ZoneLayout), nameof(ZoneLayout.AoiCellSize), 25f);
        AssertConst<float>(typeof(ClassTable), nameof(ClassTable.MaxMoveSpeed), 30f);
        AssertConst<Int32>(typeof(ClassTable), nameof(ClassTable.MaxSkills), 12);
        AssertConst<Int32>(typeof(ClassTable), nameof(ClassTable.MaxBasicSkills), 3);
        AssertConst<float>(typeof(Skills), nameof(Skills.GhostRangeSlack), 3f);
        AssertConst<float>(typeof(Skills), nameof(Skills.ClientLagSlack), 30f * 0.05f);
        AssertConst<float>(typeof(Skills), nameof(Skills.CastMoveTolerance), 0.25f);
        AssertConst<Int64>(typeof(Skills), nameof(Skills.ChainStepMs), 100);
        AssertConst<float>(typeof(Skills), nameof(Skills.ChainDamageFalloff), 0.8f);
        AssertConst<float>(typeof(Skills), nameof(Skills.LungeContactDistance), 5f);
        AssertConst<float>(typeof(SkillTable), nameof(SkillTable.MaxReach), 25f - 3f - 30f * 0.05f);
        AssertConst<Byte>(typeof(SkillTable), nameof(SkillTable.MonsterAttackSkill), 255);
        AssertConst<Byte>(typeof(SelfSkillCooldown), nameof(SelfSkillCooldown.RejectCooldown), 6);
    }
}
