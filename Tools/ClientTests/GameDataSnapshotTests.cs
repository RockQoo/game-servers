using GameClient.Net;

namespace ClientTests;

// 서버 ZoneTests GameDataSnapshotTest.cpp 와 같은 값이다: 서버와 클라이언트·봇이 같은 csv 를 같은 값으로 읽는지 본다.
// csv 수치를 일부러 고치면 두 테스트를 같이 고친다.
[TestClass]
public sealed class GameDataSnapshotTests
{
    private static readonly GameData s_data = GameData.Read(file => CsvTable.Load(Path.Combine(FindDataDir(), file)));

    [TestMethod]
    public void Zones()
    {
        Assert.HasCount(6, s_data.ZoneTable.All);
        var one = s_data.Get<ZoneLayout.Zone>(1);
        Assert.IsNotNull(one);
        Assert.AreEqual("마을", one.Value.Name);
        Assert.AreEqual((1, 0, 1), (one.Value.Column, one.Value.Row, one.Value.Server));
        Assert.AreEqual(400f, s_data.ZoneTable.ZoneSize);
        Assert.AreEqual((3, 2), (s_data.ZoneTable.Columns, s_data.ZoneTable.GridRows));
        // 행 0 이 위쪽: 마을(1) = x 400~800, y 400~800, 골렘 바위(6) = x 800~, y ~400.
        Assert.AreEqual(1u, s_data.ZoneTable.ZoneIdOf(600, 600));
        Assert.AreEqual(2u, s_data.ZoneTable.ZoneIdOf(10, 790));
        Assert.AreEqual(6u, s_data.ZoneTable.ZoneIdOf(1190, 10));
        Assert.AreEqual(2, s_data.Get<ZoneLayout.Zone>(6)!.Value.Server);
        Assert.IsNull(s_data.Get<ZoneLayout.Zone>(7));
    }

    [TestMethod]
    public void Monsters()
    {
        Assert.AreEqual(20, s_data.GetAll<MonsterLook>().Count());
        var troll = s_data.Get<MonsterLook>(9);
        Assert.IsNotNull(troll);
        Assert.AreEqual(new MonsterLook(9, "트롤", "troll", 2.8f, MonsterAi.Boss), troll.Value);
        Assert.AreEqual(MonsterAi.Dummy, s_data.Get<MonsterLook>(10)!.Value.Ai);
        Assert.AreEqual(MonsterAi.Ranged, s_data.Get<MonsterLook>(4)!.Value.Ai);
        Assert.AreEqual(new MonsterLook(18, "진흙 거인", "mud_colossus", 4.0f, MonsterAi.Boss),
            s_data.Get<MonsterLook>(18)!.Value);
        Assert.AreEqual(new MonsterLook(19, "굶주린 쥐인간", "kobold", 1.3f, MonsterAi.Melee),
            s_data.Get<MonsterLook>(19)!.Value);
        Assert.AreEqual(new MonsterLook(20, "허수아비", "scarecrow", 1.8f, MonsterAi.Dummy),
            s_data.Get<MonsterLook>(20)!.Value);
        Assert.IsNull(s_data.Get<MonsterLook>(21));
    }

    [TestMethod]
    public void Skills()
    {
        Assert.AreEqual(27, s_data.GetAll<SkillSpec>().Count());
        var lance = s_data.Get<SkillSpec>(6)!.Value;
        Assert.AreEqual(SkillShape.Line, lance.Shape);
        Assert.IsFalse(lance.IsOriginTarget);
        Assert.AreEqual((18f, 18f, 2.5f), (lance.Range, lance.Size, lance.Width));
        Assert.AreEqual(600, lance.CastMs);
        Assert.AreEqual(5.0, lance.Cooldown);
        Assert.AreEqual(18, lance.Damage);
        Assert.AreEqual(6, lance.MaxTargets);
        Assert.AreEqual(SkillEffect.None, lance.Effect);
        CollectionAssert.AreEqual(new[] { 120 }, lance.HitTimesMs!.ToArray(), "hit_times_ms(옛 hit_ms 값 그대로)");
        Assert.AreEqual((1, SkillMove.None), (lance.Count, lance.CasterMove), "새 열의 기본값");

        // 기사 기본 공격 3단(샌드박스 m x 4 + 대상 반지름 0.5m)
        var slash = s_data.Get<SkillSpec>(1)!.Value;
        Assert.AreEqual((SkillShape.Fan, 11.6f, 120f), (slash.Shape, slash.Size, slash.AngleDeg));
        Assert.AreEqual(250, slash.FirstHitMs);
        var spin = s_data.Get<SkillSpec>(9)!.Value;
        Assert.AreEqual((SkillShape.Circle, false), (spin.Shape, spin.IsOriginTarget));
        Assert.AreEqual(2600, s_data.Get<SkillSpec>(11)!.Value.LastHitMs);

        var dash = s_data.Get<SkillSpec>(14)!.Value;
        Assert.AreEqual((SkillMove.Charge, 16f, 50, 600),
            (dash.CasterMove, dash.MoveDistance, dash.MoveFromMs, dash.MoveToMs));

        var axes = s_data.Get<SkillSpec>(17)!.Value;
        Assert.IsTrue(axes.IsStraightProjectile);
        Assert.AreEqual((3, 30f, 64f), (axes.Count, axes.SpreadDeg, axes.ProjectileSpeed));

        var bolt = s_data.Get<SkillSpec>(4)!.Value;
        Assert.IsTrue(bolt.IsStraightProjectile);
        Assert.AreEqual(88f, bolt.ProjectileSpeed);

        var meteor = s_data.Get<SkillSpec>(24)!.Value;
        Assert.AreEqual(1500, meteor.CastMs);
        Assert.AreEqual(20f, meteor.Reach);

        var blink = s_data.Get<SkillSpec>(25)!.Value;
        Assert.AreEqual((SkillShape.Self, SkillMove.Blink, 32f), (blink.Shape, blink.CasterMove, blink.MoveDistance));

        var chain = s_data.Get<SkillSpec>(27)!.Value;
        Assert.AreEqual((SkillShape.Chain, 4, 22f), (chain.Shape, chain.Count, chain.ChainRange));

        var arrow = s_data.Get<SkillSpec>(30)!.Value;
        Assert.AreEqual((SkillShape.Line, 1, 0), (arrow.Shape, arrow.MaxTargets, arrow.FirstHitMs), "레이는 즉시 맞는다");

        var reflect = s_data.Get<SkillSpec>(7)!.Value;
        Assert.AreEqual(SkillShape.Self, reflect.Shape);
        Assert.AreEqual(SkillEffect.ReflectKill, reflect.Effect);
        Assert.AreEqual(15000, reflect.DurationMs);
        Assert.AreEqual(30.0, reflect.Cooldown);
        Assert.IsNull(s_data.Get<SkillSpec>(19));

        // 서버 보스 광역 기술(boss_slam). 클라이언트는 쓰지 않지만 같은 줄을 읽는다.
        var slam = s_data.Get<SkillSpec>(20)!.Value;
        Assert.AreEqual((SkillShape.Circle, false, 8f), (slam.Shape, slam.IsOriginTarget, slam.Size));
        Assert.AreEqual((1000, 6.0, 25, 16), (slam.CastMs, slam.Cooldown, slam.Damage, slam.MaxTargets));
        Assert.AreEqual(SkillOrigin.Self, s_data.Get<SkillRow>(20)!.Value.Origin, "csv 행도 같은 표에서 찾는다");
    }

    [TestMethod]
    public void Classes()
    {
        Assert.HasCount(3, s_data.ClassTable.All);
        var knight = s_data.Get<ClassSpec>((UInt32)CharacterClass.Knight)!.Value;
        Assert.AreEqual(150, knight.MaxHp);
        Assert.AreEqual(30f, knight.MoveSpeed);
        CollectionAssert.AreEqual(new Byte[] { 1, 8, 9 }, knight.BasicSkills.Select(skill => skill.Id).ToArray());
        Assert.HasCount(10, knight.QuickSkills);
        CollectionAssert.AreEqual(new Byte[] { 1, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 7 },
            knight.Skills.Select(skill => skill.Id).ToArray(), "기본 공격 단계 다음 퀵슬롯 기술(서버 ClassSpec::skills 순서)");
        Assert.AreEqual(18, knight.BasicAttack.Damage, "기술 수치는 skills.csv 줄 그대로");

        var mage = s_data.Get<ClassSpec>((UInt32)CharacterClass.Mage)!.Value;
        Assert.AreEqual(90, mage.MaxHp);
        Assert.AreEqual(27f, mage.MoveSpeed);
        Assert.HasCount(8, mage.QuickSkills);
        CollectionAssert.AreEqual(new Byte[] { 4, 21, 22, 23, 24, 25, 26, 27, 7 },
            mage.Skills.Select(skill => skill.Id).ToArray());
        Assert.AreEqual(4f, mage.Skills[1].Size);
        Assert.AreEqual(SkillEffect.ReflectKill, mage.Skills[^1].Effect);

        var archer = s_data.Get<ClassSpec>((UInt32)CharacterClass.Archer)!.Value;
        Assert.AreEqual((110, 0), (archer.MaxHp, archer.MaxMp));
        CollectionAssert.AreEqual(new Byte[] { 30 }, archer.Skills.Select(skill => skill.Id).ToArray(),
            "기술 없이 기본 공격 하나");
        Assert.IsEmpty(archer.QuickSkills);
    }

    [TestMethod]
    public void Levels()
    {
        var levels = s_data.LevelTable.All;
        Assert.HasCount(10, levels);
        Assert.AreEqual((1, 100), (levels[0].Level, levels[0].ExpToNext));
        Assert.AreEqual(new LevelSpec(5, 800, 140, 120, 140), s_data.Get<LevelSpec>(5));
        Assert.IsTrue(levels[9].IsMax);
        Assert.AreEqual((200, 150), (levels[9].HpPct, levels[9].AttackPct));
        Assert.IsNull(s_data.Get<LevelSpec>(11));
    }

    [TestMethod]
    public void ItemsNpcsAndMp()
    {
        Assert.HasCount(5, s_data.ItemTable.All);
        Assert.AreEqual(new ItemRow(1, "깃털", ItemType.Material, 1, 0, 0, 0, 0, 0, 2), s_data.ItemTable.Find(1));
        Assert.AreEqual(new ItemRow(4, "HP 물약", ItemType.Potion, 1, 0, 0, 50, 0, 20, 5), s_data.ItemTable.Find(4));
        Assert.AreEqual(new ItemRow(5, "MP 물약", ItemType.Potion, 1, 0, 0, 0, 30, 25, 6), s_data.ItemTable.Find(5));

        Assert.HasCount(6, s_data.NpcTable.All);
        var shop = s_data.NpcTable.Find(1)!.Value;
        Assert.AreEqual((NpcRole.Shop, "merchant", 0f), (shop.Role, shop.Model, shop.Wander));
        CollectionAssert.AreEqual(new UInt16[] { 4, 5 },
            s_data.NpcShopTable.All.Where(row => row.NpcId == 1).Select(row => row.ItemId).ToArray());

        Assert.AreEqual(new TrainingAreaRow(1, 1, 130f, 342f, 24f, 24f), s_data.TrainingAreaTable.Find(1));
        Assert.HasCount(1, s_data.TrainingAreaTable.All);

        var knight = s_data.Get<ClassSpec>((UInt32)CharacterClass.Knight)!.Value;
        var mage = s_data.Get<ClassSpec>((UInt32)CharacterClass.Mage)!.Value;
        Assert.AreEqual((20, 4, 1), (knight.MaxMp, knight.HpRegen, knight.MpRegen));
        Assert.AreEqual((30, 2, 2), (mage.MaxMp, mage.HpRegen, mage.MpRegen));
        CollectionAssert.AreEqual(new[] { 0, 0, 0, 2, 3, 2, 1, 2, 1, 1, 2, 3, 3 },
            knight.Skills.Select(skill => skill.MpCost).ToArray());
        CollectionAssert.AreEqual(new[] { 0, 3, 2, 2, 5, 2, 2, 3, 3 },
            mage.Skills.Select(skill => skill.MpCost).ToArray());
        Assert.IsTrue(knight.BasicSkills.All(skill => skill.MpCost == 0), "기본 공격은 MP 를 쓰지 않는다");
    }

    // props.csv 는 생성기(Tools/ZoneLayout/build-layout.mjs)가 만든다. 줄 수 대신 모양만 본다: 존마다 있고, 존 안이고, 마을에 가판대·울타리가 있다.
    [TestMethod]
    public void Props()
    {
        var props = s_data.PropTable.All;
        Assert.IsNotEmpty(props);
        foreach (var zoneId in s_data.ZoneTable.Ids)
        {
            Assert.IsTrue(props.Any(prop => prop.Zone == zoneId), $"존 {zoneId} 에 소품이 없다");
        }

        foreach (var prop in props)
        {
            Assert.IsTrue(prop.X < s_data.ZoneTable.ZoneSize && prop.Y < s_data.ZoneTable.ZoneSize,
                $"소품 {prop.Id} 가 존 밖");
        }

        var villageModels = props.Where(prop => prop.Zone == 1).Select(prop => prop.Model).ToHashSet();
        Assert.IsTrue(villageModels.IsSupersetOf(["fence", "market_stall", "fire_pit", "crate", "barrel"]));
    }

    [TestMethod]
    public void PropOutsideItsZoneFailsToLoad()
    {
        var error = Assert.ThrowsExactly<InvalidDataException>(() => GameData.Read(file => file == "props.csv"
            ? CsvTable.Parse("id,zone,model,x,y\n1,2,fence,401,10\n", file)
            : CsvTable.Load(Path.Combine(FindDataDir(), file))));
        StringAssert.Contains(error.Message, "props.csv:2 x");
        StringAssert.Contains(error.Message, "존 한 변 400 밖");
    }

    // 화면 경계선 색과 바닥 색이 읽는 값(기본 배치 server 1: 1·2, 2: 3·6, 3: 4·5).
    [TestMethod]
    public void ZoneServersAndGround()
    {
        GameData.Load(FindDataDir());
        Assert.IsTrue(ZoneLayout.IsSameProcess(1, 2));
        Assert.IsFalse(ZoneLayout.IsSameProcess(1, 3));
        Assert.IsTrue(ZoneLayout.IsSameProcess(4, 5));
        Assert.AreEqual("ZoneServer 2", ZoneLayout.ProcessOf(6));
        Assert.AreEqual(2u, ZoneLayout.IdAt(0, 0));
        Assert.AreEqual(6u, ZoneLayout.IdAt(2, 1));
        Assert.AreEqual(0u, ZoneLayout.IdAt(3, 0));
        Assert.AreEqual(0u, ZoneLayout.IdAt(-1, 0));
        Assert.AreEqual("#6f9a5a", ZoneLayout.GroundOf(1));
    }

    internal static string FindDataDir()
    {
        for (var dir = new DirectoryInfo(AppContext.BaseDirectory); dir is not null; dir = dir.Parent)
        {
            var data = Path.Combine(dir.FullName, "Shared", "Data");
            if (File.Exists(Path.Combine(data, "zones.csv")) && File.Exists(Path.Combine(data, "levels.csv")))
            {
                return data;
            }
        }

        throw new DirectoryNotFoundException("저장소 Shared/Data/ 를 찾지 못했다");
    }
}
