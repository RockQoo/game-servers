using GameClient.Net;

namespace ClientTests;

/// <summary>
/// 저장소의 실제 <c>Shared/Data/*.csv</c>를 <c>GameData.Read</c>로 읽은 값(대표 행). 서버 ZoneTests 의 <c>GameDataSnapshotTest.cpp</c>와 <b>같은 값</b>이다 --
/// 표를 읽는 코드를 CodeGen 3단계(Shared/Schema/game-data.yml 생성물)로 바꾼 뒤에도, 그리고 서버와 클라이언트·봇이 같은 csv 를 같은 값으로 읽는지 본다
/// (서버 쪽은 바꾸기 전 손 코드에서 먼저 통과시킨 값). csv 수치를 일부러 고치면 두 테스트를 같이 고친다.
/// </summary>
[TestClass]
public sealed class GameDataSnapshotTests
{
    private static readonly GameData Data = GameData.Read(file => CsvTable.Load(Path.Combine(FindDataDir(), file)));

    [TestMethod]
    public void Zones()
    {
        Assert.HasCount(4, Data.ZoneTable.All);
        var one = Data.Get<ZoneLayout.Zone>(1);
        Assert.IsNotNull(one);
        Assert.AreEqual("고블린 숲", one.Value.Name);
        Assert.AreEqual((0, 0), (one.Value.Column, one.Value.Row));
        Assert.AreEqual(200f, Data.ZoneTable.ZoneSize);
        Assert.AreEqual((2, 2), (Data.ZoneTable.Columns, Data.ZoneTable.GridRows));
        // 서버 ZoneDef: 존 1 = x 0~200, y 200~400(행 0 이 위쪽), 존 4 = x 200~, y ~200.
        Assert.AreEqual(1u, Data.ZoneTable.ZoneIdOf(10, 390));
        Assert.AreEqual(4u, Data.ZoneTable.ZoneIdOf(210, 10));
        Assert.IsNull(Data.Get<ZoneLayout.Zone>(5));
    }

    [TestMethod]
    public void Monsters()
    {
        Assert.AreEqual(10, Data.GetAll<MonsterLook>().Count());
        var troll = Data.Get<MonsterLook>(9);
        Assert.IsNotNull(troll);
        Assert.AreEqual(new MonsterLook(9, "트롤", "troll", 2.8f, MonsterAi.Boss), troll.Value);
        Assert.AreEqual(MonsterAi.Dummy, Data.Get<MonsterLook>(10)!.Value.Ai);
        Assert.AreEqual(MonsterAi.Ranged, Data.Get<MonsterLook>(4)!.Value.Ai);
        Assert.IsNull(Data.Get<MonsterLook>(11));
    }

    [TestMethod]
    public void Skills()
    {
        Assert.AreEqual(8, Data.GetAll<SkillSpec>().Count());
        var lance = Data.Get<SkillSpec>(6)!.Value;
        Assert.AreEqual(SkillShape.Line, lance.Shape);
        Assert.IsFalse(lance.OriginTarget);
        Assert.AreEqual((18f, 18f, 2.5f), (lance.Range, lance.Size, lance.Width));
        Assert.AreEqual(600, lance.CastMs);
        Assert.AreEqual(5.0, lance.Cooldown);
        Assert.AreEqual(18, lance.Damage);
        Assert.AreEqual(6, lance.MaxTargets);
        Assert.AreEqual(SkillEffect.None, lance.Effect);

        var cleave = Data.Get<SkillSpec>(2)!.Value;
        Assert.AreEqual(SkillShape.Fan, cleave.Shape);
        Assert.AreEqual(120f, cleave.AngleDeg);
        Assert.AreEqual(300, cleave.CastMs);

        var bolt = Data.Get<SkillSpec>(4)!.Value;
        Assert.IsTrue(bolt.OriginTarget);
        Assert.AreEqual(40f, bolt.ProjectileSpeed);

        var reflect = Data.Get<SkillSpec>(7)!.Value;
        Assert.AreEqual(SkillShape.Self, reflect.Shape);
        Assert.AreEqual(SkillEffect.ReflectKill, reflect.Effect);
        Assert.AreEqual(15000, reflect.DurationMs);
        Assert.AreEqual(30.0, reflect.Cooldown);
        Assert.IsNull(Data.Get<SkillSpec>(8));

        // 서버 MonsterSpec::areaSkill(트롤) = skills.csv 20(boss_slam). 클라이언트는 쓰지 않지만 같은 줄을 읽는다.
        var slam = Data.Get<SkillSpec>(20)!.Value;
        Assert.AreEqual((SkillShape.Circle, false, 8f), (slam.Shape, slam.OriginTarget, slam.Size));
        Assert.AreEqual((1000, 6.0, 25, 16), (slam.CastMs, slam.Cooldown, slam.Damage, slam.MaxTargets));
        Assert.AreEqual(SkillOrigin.Self, Data.Get<SkillRow>(20)!.Value.Origin, "csv 행도 같은 표에서 찾는다");
    }

    [TestMethod]
    public void Classes()
    {
        Assert.HasCount(2, Data.ClassTable.All);
        var knight = Data.Get<ClassSpec>((uint)CharacterClass.Knight)!.Value;
        Assert.AreEqual(150, knight.MaxHp);
        Assert.AreEqual(30f, knight.MoveSpeed);
        CollectionAssert.AreEqual(new byte[] { 1, 2, 3, 7 }, knight.Skills.Select(skill => skill.Id).ToArray());
        Assert.AreEqual(20, knight.BasicAttack.Damage, "기술 수치는 skills.csv 줄 그대로");

        var mage = Data.Get<ClassSpec>((uint)CharacterClass.Mage)!.Value;
        Assert.AreEqual(90, mage.MaxHp);
        Assert.AreEqual(27f, mage.MoveSpeed);
        CollectionAssert.AreEqual(new byte[] { 4, 5, 6, 7 }, mage.Skills.Select(skill => skill.Id).ToArray());
        Assert.AreEqual(6f, mage.Skills[1].Size);
        Assert.AreEqual(SkillEffect.ReflectKill, mage.Skills[3].Effect);
    }

    [TestMethod]
    public void Levels()
    {
        var levels = Data.LevelTable.All;
        Assert.HasCount(10, levels);
        Assert.AreEqual((1, 100), (levels[0].Level, levels[0].ExpToNext));
        Assert.AreEqual(new LevelSpec(5, 800, 140, 120), Data.Get<LevelSpec>(5));
        Assert.IsTrue(levels[9].IsMax);
        Assert.AreEqual((200, 150), (levels[9].HpPct, levels[9].AttackPct));
        Assert.IsNull(Data.Get<LevelSpec>(11));
    }

    private static string FindDataDir()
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
