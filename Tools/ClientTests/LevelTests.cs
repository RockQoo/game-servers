using GameClient.Net;

namespace ClientTests;

/// <summary>
/// 경험치·레벨(Docs/levels.html)의 클라이언트 쪽: 패킷 읽기(로그인 결과·입장 스냅샷·출현·레벨 업 통지·LevelUpdate 태스크)와 levels.csv 검사.
/// 바이트는 서버 <c>PacketFormatTest</c>가 보는 것과 같은 배치다.
/// </summary>
[TestClass]
public sealed class LevelTests
{
    private const string Header = "level,exp_to_next,hp_pct,attack_pct\n";

    private static byte[] Bytes(params object[] values)
    {
        var body = new List<byte>();
        foreach (var value in values)
        {
            switch (value)
            {
                case byte b:
                    body.Add(b);
                    break;
                case ushort u:
                    body.AddRange(BitConverter.GetBytes(u));
                    break;
                case int i:
                    body.AddRange(BitConverter.GetBytes(i));
                    break;
                case long l:
                    body.AddRange(BitConverter.GetBytes(l));
                    break;
                case float f:
                    body.AddRange(BitConverter.GetBytes(f));
                    break;
                case string s:
                    var text = System.Text.Encoding.UTF8.GetBytes(s);
                    body.AddRange(BitConverter.GetBytes((ushort)text.Length));
                    body.AddRange(text);
                    break;
                default:
                    throw new ArgumentException($"모르는 값 {value}");
            }
        }

        return [.. body];
    }

    // W2CLogin: errorCode + playerId + 이름 + 직업 + 레벨(1) + 경험치(4). 레벨이 없는(잘린) 응답은 읽지 않는다.
    [TestMethod]
    public void LoginResultCarriesTheLevelAfterTheClass()
    {
        var body = Bytes(0, 77L, "새이름", (byte)1, (byte)4, 120);
        Assert.IsTrue(Packets.TryReadLoginResult(body, out var error, out var playerId, out var name, out var characterClass, out var level));
        Assert.AreEqual(0, error);
        Assert.AreEqual(77L, playerId);
        Assert.AreEqual("새이름", name);
        Assert.AreEqual(CharacterClass.Knight, characterClass);
        Assert.AreEqual(new Packets.LevelInfo(4, 120), level);

        Assert.IsFalse(Packets.TryReadLoginResult(body.AsSpan(0, body.Length - 1), out _, out _, out _, out _, out _));
    }

    // Z2CPlayerSnapshot: 레벨·경험치가 맨 앞, 그 뒤 재화·가방·우편.
    [TestMethod]
    public void SnapshotStartsWithTheLevel()
    {
        var body = Bytes((byte)3, 42, (ushort)1, (byte)1, 1234L, (ushort)0, (ushort)0, (ushort)0);
        Assert.IsTrue(Packets.TryReadPlayerSnapshot(body, out var level, out var gold, out var items, out var totalMails, out var mails));
        Assert.AreEqual(new Packets.LevelInfo(3, 42), level);
        Assert.AreEqual(1234L, gold);
        Assert.IsEmpty(items);
        Assert.AreEqual(0, totalMails);
        Assert.IsEmpty(mails);
    }

    // Z2CUnitAppear: 유닛마다 27바이트, 맨 끝이 레벨(몬스터 0).
    [TestMethod]
    public void UnitAppearIs27BytesWithTheLevelLast()
    {
        var body = Bytes((ushort)2,
            7L, (byte)1, (byte)2, 1.5f, 2.5f, 40, 60, (byte)0,
            9L, (byte)0, (byte)2, -3f, 4f, 90, 90, (byte)6);
        Assert.HasCount(2 + (27 * 2), body);
        Assert.IsTrue(Packets.TryReadUnitAppear(body, out var units));
        Assert.HasCount(2, units);
        Assert.AreEqual((byte)0, units[0].Level);
        Assert.AreEqual(UnitKind.Player, units[1].Kind);
        Assert.AreEqual((byte)2, units[1].Variant);
        Assert.AreEqual(90, units[1].MaxHp);
        Assert.AreEqual((byte)6, units[1].Level);

        Assert.IsFalse(Packets.TryReadUnitAppear(body.AsSpan(0, body.Length - 1), out _), "모자란 바이트");
    }

    // Z2CLevelUpNotify 17바이트, LevelUpdate 태스크 본문 = 새 값 + 이전 값(10바이트).
    [TestMethod]
    public void LevelUpNotifyAndLevelTaskAreRead()
    {
        Assert.AreEqual(PacketId.Z2CLevelUpNotify, Enum.Parse<PacketId>("1015"), "서버 PacketId.h 와 같은 값");
        var notify = Bytes(42L, (byte)3, 180, 180);
        Assert.IsTrue(Packets.TryReadLevelUp(notify, out var unitId, out var level, out var hp, out var maxHp));
        Assert.AreEqual((42L, (byte)3, 180, 180), (unitId, level, hp, maxHp));
        Assert.IsFalse(Packets.TryReadLevelUp(notify.AsSpan(0, 16), out _, out _, out _, out _));

        Assert.AreEqual("0401", $"{TaskKinds.LevelUpdate:X4}", "서버 ETaskType::LevelUpdate 와 같은 값");
        var payload = Bytes((byte)2, 20, (byte)1, 90);
        Assert.IsTrue(TaskKinds.TryReadLevelUpdate(new Packets.TaskRecord(TaskKinds.LevelUpdate, payload), out var next, out var previous));
        Assert.AreEqual(new Packets.LevelInfo(2, 20), next);
        Assert.AreEqual(new Packets.LevelInfo(1, 90), previous);
        Assert.IsFalse(TaskKinds.TryReadLevelUpdate(new Packets.TaskRecord(TaskKinds.LevelUpdate, payload[..9]), out _, out _));
    }

    // 저장소 levels.csv 를 서버와 같은 검사로 읽는다. 막대·글자·받은 양 셈.
    [TestMethod]
    public void RepositoryLevelsLoadAndDescribe()
    {
        var levels = LevelTable.Load(CsvTable.Load(Path.Combine(FindDataDir(), "levels.csv")));
        Assert.AreEqual((byte)1, levels.All[0].Level);
        Assert.IsTrue(levels.All[^1].IsMax);
        Assert.AreEqual(levels.All.Count, levels.MaxLevel);
        Assert.AreEqual(100, levels.All[0].HpPct);

        var need = levels.ExpToNext(1);
        Assert.AreEqual($"Lv 1  0 / {need}", levels.Describe(Packets.LevelInfo.Start));
        Assert.AreEqual(0.5f, levels.ExpRatio(new Packets.LevelInfo(1, need / 2)), 0.01f);
        Assert.AreEqual($"Lv {levels.MaxLevel} (최대)", levels.Describe(new Packets.LevelInfo(levels.MaxLevel, 0)));
        Assert.AreEqual(1f, levels.ExpRatio(new Packets.LevelInfo(levels.MaxLevel, 0)));

        // 1·90 -> 2·20 이면 레벨 1 의 필요량을 넘어 받은 양 = need - 90 + 20.
        var gained = levels.TotalExp(new Packets.LevelInfo(2, 20)) - levels.TotalExp(new Packets.LevelInfo(1, 90));
        Assert.AreEqual(need - 90 + 20, gained);
    }

    [TestMethod]
    public void BrokenLevelsThrowWithTheFileAndLine()
    {
        void Expect(string rows, string expected)
        {
            var ex = Assert.ThrowsExactly<InvalidDataException>(() => LevelTable.Load(CsvTable.Parse(Header + rows, "levels.csv")));
            StringAssert.Contains(ex.Message, expected);
        }

        Expect("1,100,100,100\n1,0,110,105\n", "levels.csv:3 level 레벨 1 이 겹친다");
        Expect("1,100,100,100\n3,0,110,105\n", "빈 칸 없이");
        Expect("1,100,110,100\n2,0,120,105\n", "레벨 1 의 hp_pct");
        Expect("1,0,100,100\n2,0,110,105\n", "뒤에 줄이 더 있다");
        Expect("1,100,100,100\n2,200,110,105\n", "마지막 줄(레벨 2)");
        Expect(string.Empty, "레벨이 하나도 없다");
    }

    private static string FindDataDir()
    {
        for (var dir = new DirectoryInfo(AppContext.BaseDirectory); dir is not null; dir = dir.Parent)
        {
            var data = Path.Combine(dir.FullName, "Shared", "Data");
            if (File.Exists(Path.Combine(data, "levels.csv")))
            {
                return data;
            }
        }

        throw new InvalidOperationException("Shared/Data/levels.csv 를 찾지 못했다");
    }
}
