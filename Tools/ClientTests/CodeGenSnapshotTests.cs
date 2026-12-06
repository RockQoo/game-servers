using GameClient.Net;

namespace ClientTests;

/// <summary>
/// CodeGen(Shared/Schema/*.yml → Src/Client/Scripts/Net/Gen) 1단계에서 손 정의를 생성물로 바꿀 때 <b>값이 하나도 달라지지 않았는지</b> 본다.
/// 아래 표는 생성 전 손 코드(Protocol.cs·ClassTable.cs·SkillTable.cs·SkillTracking.cs, 서버 Common 헤더)에서 옮겨 적은 값이다 --
/// yml 을 고쳐 이 값이 바뀌면 와이어·DB 에 실린 옛 값과 어긋나므로 실패한다(일부러 바꾼 것이면 이 표도 같이 고친다).
/// 와이어에 실리는 열거형은 밑 타입(바이트 수)도 본다. 서버 쪽 같은 검사는 ZoneTests 의 CodeGenSnapshotTest.cpp.
/// </summary>
[TestClass]
public sealed class CodeGenSnapshotTests
{
    private static void AssertEnum<T>(Type underlying, params (string Name, long Value)[] expected) where T : struct, Enum
    {
        Assert.AreEqual(underlying, Enum.GetUnderlyingType(typeof(T)), $"{typeof(T).Name} 밑 타입");
        var actual = Enum.GetNames<T>().Select(name => (name, Convert.ToInt64(Enum.Parse<T>(name)))).ToList();
        CollectionAssert.AreEquivalent(expected.ToList(), actual, $"{typeof(T).Name} 이름·값");
    }

    [TestMethod]
    public void PacketIdKeepsClientBandValues()
    {
        // 생성 전 C# 에 없던 C2ZMailBuy(6)는 서버에 원래 있던 값이 C# 에도 생긴 것이다(서버 PacketId.h 와 같은 값).
        AssertEnum<PacketId>(typeof(ushort),
            ("C2ZEcho", 1), ("C2ZChat", 2), ("C2ZMove", 3), ("C2ZMailAdd", 4), ("C2ZMailDel", 5), ("C2ZMailBuy", 6), ("C2ZAttack", 7), ("C2ZPickup", 8),
            ("Z2CEcho", 1001), ("Z2CChatNotify", 1002), ("Z2CMoveNotify", 1003), ("Z2CEnterZoneNotify", 1004), ("Z2CTaskResult", 1007),
            ("Z2CUnitAppear", 1008), ("Z2CUnitDisappear", 1009), ("Z2CAttackNotify", 1010), ("Z2CAttackRejected", 1011), ("Z2CRespawnNotify", 1012),
            ("Z2CPlayerSnapshot", 1013), ("Z2CSkillNotify", 1014), ("Z2CLevelUpNotify", 1015),
            ("C2WLogin", 2001), ("W2CLogin", 3002));
    }

    [TestMethod]
    public void WireEnumsKeepValuesAndSizes()
    {
        AssertEnum<UnitKind>(typeof(byte), ("Player", 0), ("Monster", 1), ("Loot", 2));
        AssertEnum<ItemType>(typeof(ushort), ("None", 0), ("Feather", 1), ("Fur", 2), ("Claw", 3));
        AssertEnum<CurrencyType>(typeof(byte), ("None", 0), ("Gold", 1));
        AssertEnum<CharacterClass>(typeof(byte), ("None", 0), ("Knight", 1), ("Mage", 2));
        AssertEnum<SkillShape>(typeof(byte), ("Single", 0), ("Circle", 1), ("Fan", 2), ("Line", 3), ("Self", 4));
        AssertEnum<SkillEffect>(typeof(byte), ("None", 0), ("ReflectKill", 1));
        AssertEnum<SkillPhase>(typeof(byte), ("CastStart", 0), ("CastCancel", 1), ("Launch", 2), ("EffectStart", 3));
        AssertEnum<AttackReject>(typeof(byte),
            ("UnknownSkill", 1), ("AttackerDead", 2), ("NoTarget", 3), ("TargetDead", 4), ("OutOfRange", 5), ("Cooldown", 6), ("Casting", 7));
    }

    [TestMethod]
    public void ErrorCodeMatchesServer()
    {
        AssertEnum<ErrorCode>(typeof(int),
            ("Success", 0), ("InvalidPayload", 1), ("RequestAborted", 2), ("TaskWriteFailed", 3),
            ("MailNotFound", 100), ("MailAlreadyExists", 101), ("MailBoxNotFound", 102), ("MailBoxFull", 103), ("MailTextTooLong", 104),
            ("MailInvalidDuration", 105), ("MailPriceMismatch", 106), ("MailInvalidText", 107),
            ("NotEnoughCurrency", 200), ("UnknownCurrencyType", 201), ("InvalidCurrencyAmount", 202),
            ("LoginInvalidInput", 300), ("LoginWrongPassword", 301), ("LoginDbFailure", 302), ("LoginAlreadyAuthenticated", 303),
            ("LoginNoZoneAvailable", 304), ("LoginInProgress", 305), ("LoginPreviousSessionClosing", 306), ("LoginClassRequired", 307),
            ("BagFull", 400), ("ItemNotFound", 401), ("UnknownItemType", 402), ("InvalidItemCount", 403),
            ("LootNotFound", 500), ("LootTooFar", 501), ("LootAlreadyTaken", 502), ("ZoneTransferInProgress", 503), ("LootPickerDead", 504),
            ("InvalidExpAmount", 600));
        AssertConst<int>(typeof(ErrorText), nameof(ErrorText.ClassRequired), 307);
        Assert.AreEqual("비밀번호가 다릅니다", ErrorText.Describe(301));
        Assert.AreEqual("알 수 없는 오류(999)", ErrorText.Describe(999));
    }

    // 상수는 컴파일 때 접혀 분석기가 "늘 참"이라 하므로, 어셈블리에 실린 const 값을 리플렉션으로 꺼내 본다(타입까지 같아야 통과).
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
        AssertConst<ushort>(typeof(TaskKinds), nameof(TaskKinds.MailAdd), 0x0101);
        AssertConst<ushort>(typeof(TaskKinds), nameof(TaskKinds.MailDel), 0x0102);
        AssertConst<ushort>(typeof(TaskKinds), nameof(TaskKinds.CurrencyUpdate), 0x0201);
        AssertConst<ushort>(typeof(TaskKinds), nameof(TaskKinds.ItemAdd), 0x0301);
        AssertConst<ushort>(typeof(TaskKinds), nameof(TaskKinds.ItemCount), 0x0302);
        AssertConst<ushort>(typeof(TaskKinds), nameof(TaskKinds.LevelUpdate), 0x0401);

        AssertConst<int>(typeof(Packets), nameof(Packets.MaxChatBytes), 256);
        AssertConst<int>(typeof(ContentLimit), nameof(ContentLimit.MaxBagSlots), 20);
        AssertConst<float>(typeof(Pickup), nameof(Pickup.Range), 3f);
        AssertConst<float>(typeof(ZoneLayout), nameof(ZoneLayout.AoiCellSize), 25f);
        AssertConst<float>(typeof(ClassTable), nameof(ClassTable.MaxMoveSpeed), 30f);
        AssertConst<int>(typeof(ClassTable), nameof(ClassTable.MaxSkills), 4);
        AssertConst<float>(typeof(Skills), nameof(Skills.GhostRangeSlack), 3f);
        AssertConst<float>(typeof(Skills), nameof(Skills.ClientLagSlack), 30f * 0.05f);
        AssertConst<float>(typeof(Skills), nameof(Skills.CastMoveTolerance), 0.25f);
        AssertConst<float>(typeof(SkillTable), nameof(SkillTable.MaxReach), 25f - 3f - 30f * 0.05f);
        AssertConst<byte>(typeof(SkillTable), nameof(SkillTable.MonsterAttackSkill), 255);
        AssertConst<byte>(typeof(SelfSkillCooldown), nameof(SelfSkillCooldown.RejectCooldown), 6);
    }
}
