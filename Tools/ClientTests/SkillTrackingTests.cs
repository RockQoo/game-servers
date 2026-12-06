using GameClient.Net;

[assembly: Parallelize(Scope = ExecutionScope.MethodLevel)]

namespace ClientTests;

/// <summary>
/// 화면 동기 측정의 예고 짝짓기(<see cref="SkillWarnings"/>). Docs/combat-sync.html 의 예고 비율·선행 시간이 이 판정에 기댄다.
/// 시전자 7 한 명의 통지·결과를 시각 순서대로 넣고 결과마다 선행 시간(ms, 예고 없으면 null)을 본다.
/// </summary>
[TestClass]
public sealed class SkillWarningsTests
{
    private const long Caster = 7;
    private const long Target = 100;
    private const int FlightMs = 500;   // Run 의 Launch 비행 시간(마력탄 최대 사거리 20 / 속도 40)

    private static List<int?> Run(byte skill, params (double T, SkillPhase? Notify)[] events)
    {
        var tracker = new SkillWarnings();
        var leads = new List<int?>();
        foreach (var (t, notify) in events)
        {
            if (notify is { } phase)
            {
                tracker.OnNotify(Caster, skill, Target, phase, FlightMs, t);
            }
            else
            {
                var lead = tracker.OnResult(Caster, skill, Target, t);
                leads.Add(lead is { } l ? (int)Math.Round(l * 1000) : null);
            }
        }

        return leads;
    }

    // 리뷰 R4: Launch 한 번에 결과 둘(둘째의 Launch 는 시전자 Near 밖이라 못 받음) -- 예고는 첫 결과에만.
    [TestMethod]
    public void OneLaunchPairsWithOneResultOnly()
    {
        var leads = Run(4, (0.0, SkillPhase.Launch), (0.5, null), (1.5, null));
        CollectionAssert.AreEqual(new int?[] { 500, null }, leads);
    }

    // 리뷰 R1(Codex): 같은 기술 투사체 두 개가 결과보다 먼저 날아가면(쿨다운 100ms < 비행 500ms) 둘 다 예고된 것이다.
    [TestMethod]
    public void TwoLaunchesInFlightOfTheSameSkillBothPair()
    {
        var leads = Run(4, (0.0, SkillPhase.Launch), (0.1, SkillPhase.Launch), (0.5, null), (0.6, null));
        CollectionAssert.AreEqual(new int?[] { 500, 500 }, leads);
    }

    // 대상·비행 시간까지 넣는 판(투사체). 결과 줄의 Target 은 결과의 대상.
    private static List<int?> RunTargeted(byte skill, params (double T, SkillPhase? Notify, long Target, int DurationMs)[] events)
    {
        var tracker = new SkillWarnings();
        var leads = new List<int?>();
        foreach (var (t, notify, target, durationMs) in events)
        {
            if (notify is { } phase)
            {
                tracker.OnNotify(Caster, skill, target, phase, durationMs, t);
            }
            else
            {
                var lead = tracker.OnResult(Caster, skill, target, t);
                leads.Add(lead is { } l ? (int)Math.Round(l * 1000) : null);
            }
        }

        return leads;
    }

    // 리뷰 C1-02·R2: 결과가 끝내 오지 않은 Launch(대상이 먼저 죽음, 관찰자가 대상 Near 밖)가 앞에 남아도 뒤 결과가 한 발씩 밀리지 않는다.
    [TestMethod]
    public void LaunchWithoutResultDoesNotShiftLaterResults()
    {
        var leads = RunTargeted(4, (0.0, SkillPhase.Launch, 100, 500), (1.0, SkillPhase.Launch, 100, 500), (1.5, null, 100, 0),
                                (2.0, SkillPhase.Launch, 100, 500), (2.5, null, 100, 0));
        CollectionAssert.AreEqual(new int?[] { 500, 500 }, leads);
    }

    // 리뷰 R2: 비행 시간이 달라 결과 순서가 Launch 순서와 뒤집혀도(먼 대상 먼저 쏘고 가까운 대상 나중) 제 Launch 와 짝짓는다.
    [TestMethod]
    public void ResultsInReverseOrderPairWithTheirOwnLaunch()
    {
        var leads = RunTargeted(4, (0.0, SkillPhase.Launch, 100, 800), (0.1, SkillPhase.Launch, 200, 200), (0.3, null, 200, 0), (0.8, null, 100, 0));
        CollectionAssert.AreEqual(new int?[] { 200, 800 }, leads);
    }

    // 같은 대상이라도 예상 도착이 이른 것부터(대상이 다가와 둘째 비행이 짧아진 경우).
    [TestMethod]
    public void SameTargetResultsPairByExpectedArrival()
    {
        var leads = RunTargeted(4, (0.0, SkillPhase.Launch, 100, 800), (0.1, SkillPhase.Launch, 100, 200), (0.3, null, 100, 0), (0.8, null, 100, 0));
        CollectionAssert.AreEqual(new int?[] { 200, 800 }, leads);
    }

    // 리뷰 C1-01·R1: 결과 없는 Launch(먼 대상, 비행 길게)가 아직 버려지기 전에, 쿨다운 뒤 가까워진 같은 대상에 쏜 다음 Launch 의 결과가 오면
    // 예상 도착이 결과 시각에 가장 가까운 것(다음 Launch)과 짝짓는다. 가장 이른 예상 도착을 고르던 때는 앞 Launch 와 짝지어 약 1초 부풀었다.
    [TestMethod]
    public void ResultAfterLaunchWithoutResultPairsWithTheClosestArrival()
    {
        var leads = RunTargeted(4, (0.0, SkillPhase.Launch, 100, 612), (1.0, SkillPhase.Launch, 100, 50), (1.1, null, 100, 0));
        CollectionAssert.AreEqual(new int?[] { 100 }, leads);

        leads = RunTargeted(4, (0.0, SkillPhase.Launch, 100, 600), (1.0, SkillPhase.Launch, 100, 50), (1.05, null, 100, 0));
        CollectionAssert.AreEqual(new int?[] { 50 }, leads);
    }

    // 범위 시전: 같은 틱 결과 셋 + 경계 너머 0.2초 뒤 하나는 같은 시전, 첫 결과에서 창(0.5초)을 넘긴 결과는 예고 없음.
    [TestMethod]
    public void AreaCastPairsResultsWithinTheSameCastWindow()
    {
        var leads = Run(5, (0.0, SkillPhase.CastStart), (1.0, null), (1.0, null), (1.0, null), (1.2, null), (1.6, null));
        CollectionAssert.AreEqual(new int?[] { 1000, 1000, 1000, 1200, null }, leads);
    }

    [TestMethod]
    public void ResultAfterCastCancelIsNotWarned()
    {
        var leads = Run(5, (0.0, SkillPhase.CastStart), (0.3, SkillPhase.CastCancel), (1.0, null));
        CollectionAssert.AreEqual(new int?[] { null }, leads);
    }

    [TestMethod]
    public void WarningOlderThanMaxLeadIsDropped()
    {
        var leads = Run(4, (0.0, SkillPhase.Launch), (SkillWarnings.MaxLead + 0.1, null));
        CollectionAssert.AreEqual(new int?[] { null }, leads);
    }

    // 리뷰 C1-06: 결과가 오지 않은 예고(대상이 먼저 죽은 Launch, 모두 피한 시전, 사라진 시전자)도 시간이 지나면 지운다.
    [TestMethod]
    public void StaleWarningsArePrunedByTime()
    {
        var tracker = new SkillWarnings();
        for (long caster = 1; caster <= 100; ++caster)
        {
            tracker.OnNotify(caster, 4, Target, SkillPhase.Launch, FlightMs, 0.0);
            tracker.OnNotify(caster, 5, Target, SkillPhase.CastStart, 1000, 0.0);
        }

        tracker.OnResult(1, 5, Target, 1.0);   // 시전 하나는 결과를 받아 창이 열린다
        Assert.AreEqual(200, tracker.Count);

        tracker.OnNotify(999, 4, Target, SkillPhase.Launch, FlightMs, SkillWarnings.MaxLead + 1.0);   // 다른 시전자의 통지 하나가 정리를 부른다
        Assert.AreEqual(1, tracker.Count);
    }
}

/// <summary>내 시전 중 표시(<see cref="CastLock"/>). 리뷰 C1-05(거절되면 미리 막은 시전을 푼다).</summary>
[TestClass]
public sealed class CastLockTests
{
    private static readonly SkillSpec Lance = new(6, "mage_lance", "번개 창", SkillShape.Line, false, 18, 18, 0, 2.5f, 600, 5, 18, 0, 6);
    private static readonly SkillSpec Bolt = new(4, "mage_bolt", "마력탄", SkillShape.Single, true, 20, 0, 0, 0, 0, 1, 15, 40, 1);

    [TestMethod]
    public void RejectedCastSkillUnlocksImmediately()
    {
        var castLock = new CastLock();
        castLock.OnSent(Lance, 10.0);
        Assert.IsTrue(castLock.IsCasting(10.005), "보낸 직후엔 미리 막는다");
        Assert.IsTrue(castLock.OnRejected(Lance.Id));
        Assert.IsFalse(castLock.IsCasting(10.02), "그 기술이 거절되면 바로 풀린다");
    }

    [TestMethod]
    public void OtherRejectionsDoNotTouchARunningCast()
    {
        var castLock = new CastLock();
        castLock.OnSent(Lance, 20.0);
        castLock.OnCastStart(600, 20.01);
        Assert.IsFalse(castLock.OnRejected(Bolt.Id));
        Assert.IsTrue(castLock.IsCasting(20.3), "다른 기술 거절은 시전 중 표시를 건드리지 않는다");
        Assert.IsFalse(castLock.OnRejected(Lance.Id));
        Assert.IsTrue(castLock.IsCasting(20.3), "CastStart 를 받은 뒤의 거절은 푸는 대상이 아니다");
        castLock.OnCastCancel();
        Assert.IsFalse(castLock.IsCasting(20.3), "취소 통지면 풀린다");
    }

    [TestMethod]
    public void InstantSkillDoesNotLock()
    {
        var castLock = new CastLock();
        castLock.OnSent(Bolt, 30.0);
        Assert.IsFalse(castLock.IsCasting(30.0));
    }
}

/// <summary>클라이언트 표 검사가 서버 <c>SkillTable::Validate</c>와 같은 것을 막나(리뷰 C1-03·R3).</summary>
[TestClass]
public sealed class SkillTableTests
{
    [TestMethod]
    public void WideLineIsLimitedByReach()
    {
        var wide = new SkillSpec(1, "a", "a", SkillShape.Line, false, 20, 20, 0, 100, 0, 1, 1, 0, 4);
        Assert.AreEqual(MathF.Sqrt((20 * 20) + (50 * 50)), wide.Reach, 0.01f);
        StringAssert.StartsWith(SkillTable.Validate(wide), "range 닿는 곳");
    }

    [TestMethod]
    public void SingleTargetWithCastIsRejected()
    {
        var castSingle = new SkillSpec(1, "a", "a", SkillShape.Single, true, 5, 0, 0, 0, 500, 1, 1, 0, 1);
        StringAssert.StartsWith(SkillTable.Validate(castSingle), "cast_ms");
    }

    [TestMethod]
    public void LanceIsValid()
    {
        var lance = new SkillSpec(6, "mage_lance", "번개 창", SkillShape.Line, false, 18, 18, 0, 2.5f, 600, 5, 18, 0, 6);
        Assert.IsNull(SkillTable.Validate(lance));
    }

    // 자기 효과(반사 처치, Docs/farming.html): 서버와 같은 줄을 받고 같은 줄을 막는다. 대상이 없고 닿는 곳은 0 이다.
    private static readonly SkillSpec Reflect = new(7, "reflect_kill", "반사 처치", SkillShape.Self, false, 0, 0, 0, 0, 0, 30, 0, 0, 1,
                                                    SkillEffect.ReflectKill, 15000);

    [TestMethod]
    public void ReflectIsAValidSelfSkillWithoutTargetOrReach()
    {
        Assert.IsNull(SkillTable.Validate(Reflect));
        Assert.IsTrue(Reflect.IsSelf);
        Assert.IsFalse(Reflect.NeedsTarget);
        Assert.IsFalse(Reflect.IsArea);
        Assert.AreEqual(0f, Reflect.Reach);
    }

    [TestMethod]
    public void SelfSkillNeedsAnEffectAndADurationAndNothingElse()
    {
        StringAssert.StartsWith(SkillTable.Validate(Reflect with { Effect = SkillEffect.None }), "effect self");
        StringAssert.StartsWith(SkillTable.Validate(Reflect with { DurationMs = 0 }), "duration_ms self");
        StringAssert.StartsWith(SkillTable.Validate(Reflect with { OriginTarget = true }), "origin self");
        StringAssert.StartsWith(SkillTable.Validate(Reflect with { Range = 5 }), "range self");
        StringAssert.StartsWith(SkillTable.Validate(Reflect with { Damage = 9 }), "damage self");
        StringAssert.StartsWith(SkillTable.Validate(Reflect with { CastMs = 500 }), "cast_ms self");
        var bolt = new SkillSpec(4, "mage_bolt", "마력탄", SkillShape.Single, true, 20, 0, 0, 0, 0, 1, 15, 40, 1);
        StringAssert.StartsWith(SkillTable.Validate(bolt with { Effect = SkillEffect.ReflectKill }), "effect 효과·duration_ms 는 self 모양만");
        StringAssert.StartsWith(SkillTable.Validate(bolt with { DurationMs = 1000 }), "effect 효과·duration_ms 는 self 모양만");
    }

    [TestMethod]
    public void EffectColumnsAreOptionalAndUnknownEffectIsRejected()
    {
        const string oldHeader = "id,key,name,shape,origin,range,size,angle,width,cast_ms,cooldown_ms,damage,projectile_speed,max_targets\n";
        var old = SkillTable.Load(CsvTable.Parse(oldHeader + "1,a,a,single,target,5,0,0,0,0,600,20,0,1\n", "skills.csv"));
        Assert.AreEqual(SkillEffect.None, old.Rows[1].Effect, "effect 열이 없는 옛 표는 none");

        const string header = "id,key,name,shape,origin,range,size,angle,width,cast_ms,cooldown_ms,damage,projectile_speed,max_targets,effect,duration_ms\n";
        var ex = Assert.ThrowsExactly<InvalidDataException>(() =>
            SkillTable.Load(CsvTable.Parse(header + "7,r,r,self,self,0,0,0,0,0,30000,0,0,1,shield,15000\n", "skills.csv")));
        StringAssert.Contains(ex.Message, "skills.csv:2 effect 모르는 효과: 'shield'");
    }

    // 저장소의 실제 표(Shared/Data/skills.csv·classes.csv): 반사 처치가 두 직업의 넷째 칸(키 4)이다. 서버 SkillTest 와 같은 기대.
    [TestMethod]
    public void RealTablesGiveBothClassesReflectInTheFourthSlot()
    {
        var data = FindDataDir();
        var skills = SkillTable.Load(CsvTable.Load(Path.Combine(data, "skills.csv")));
        var reflect = skills.Rows[7];
        Assert.AreEqual(SkillShape.Self, reflect.Shape);
        Assert.AreEqual(SkillEffect.ReflectKill, reflect.Effect);
        Assert.AreEqual(15000, reflect.DurationMs);
        Assert.AreEqual(30.0, reflect.Cooldown);

        var classes = ClassTable.Load(CsvTable.Load(Path.Combine(data, "classes.csv")));
        classes.PostLoad(skills);
        foreach (var spec in classes.Rows.Values)
        {
            Assert.HasCount(4, spec.Skills, $"{spec.Name} 기술 4칸");
            Assert.AreEqual((byte)7, spec.Skills[3].Id, $"{spec.Name} 넷째 칸 = 반사 처치");
        }
    }

    // 리뷰 R4·C1-04: 자기 효과 기술은 시전 중엔 보내지 않는다(서버가 Casting 으로 거절). 쿨다운 중에도 보내지 않는다.
    [TestMethod]
    public void SelfSkillIsNotSentWhileCastingOrCoolingDown()
    {
        Assert.IsFalse(SelfSkillCooldown.CanSend(casting: true, now: 10, readyAt: 0), "시전 중");
        Assert.IsFalse(SelfSkillCooldown.CanSend(casting: false, now: 10, readyAt: 11), "쿨다운 중");
        Assert.IsTrue(SelfSkillCooldown.CanSend(casting: false, now: 11, readyAt: 11));
    }

    // 리뷰 R4·C1-04: 보내면 예상 쿨다운을 걸고, 서버가 거절하면(Casting 등) 보내기 전 값으로 되돌린다. Cooldown 거절은 잠시 뒤(RetryAfterCooldown) 다시.
    // 켜졌다는 통지(EffectStart)를 받으면 확정이고 그 뒤 늦은 거절은 건드리지 않는다.
    [TestMethod]
    public void RejectedSelfSkillRestoresTheExpectedCooldown()
    {
        var tracker = new SelfSkillCooldown();
        Assert.AreEqual(40.0, tracker.OnSent(7, 3, readyAt: 5, now: 10, cooldown: 30));
        Assert.AreEqual((3, 5.0), tracker.OnRejected(7, reason: 7, now: 10.1), "Casting 거절 -> 칸 3 을 보내기 전 5 로");
        Assert.IsNull(tracker.OnRejected(7, reason: 7, now: 10.2), "한 번만 되돌린다");

        _ = tracker.OnSent(7, 3, readyAt: 5, now: 10, cooldown: 30);
        Assert.IsNull(tracker.OnRejected(1, reason: 7, now: 10.1), "다른 기술의 거절은 상관없다");
        Assert.AreEqual((3, 10.1 + SelfSkillCooldown.RetryAfterCooldown), tracker.OnRejected(7, reason: SelfSkillCooldown.RejectCooldown, now: 10.1),
                        "서버도 아직 쿨다운이면 잠시 뒤 다시(매 프레임은 아니다)");

        _ = tracker.OnSent(7, 3, readyAt: 5, now: 10, cooldown: 30);
        Assert.AreEqual((3, 40.5), tracker.OnEffectStart(7, now: 10.5), "켜짐 = 성공 한 번, 쿨다운은 받은 시각부터");
        Assert.IsNull(tracker.OnEffectStart(7, now: 10.6), "보내지 않은 켜짐은 세지 않는다");
        Assert.IsNull(tracker.OnRejected(7, reason: 7, now: 10.7), "확정된 뒤엔 되돌리지 않는다");
    }

    // 2차 리뷰 C1-03: 쿨다운을 보낸 시각으로 세면, 첫 요청의 지연(0.2초)보다 다음 요청의 지연(0.05초)이 짧을 때 서버가 아직 쿨다운(서버 시작 0.2 + 30)이라
    // Cooldown 으로 거절하고, 되돌리지 않으면 다음 시도가 다시 30초 뒤(실효 쿨다운 약 60초)가 된다. 지금은 켜짐을 받은 시각부터 세 서버보다 먼저 보내지 않고,
    // 그래도 Cooldown 거절이 오면(켜짐 통지를 못 받음) 잠시 뒤 다시 보낸다.
    [TestMethod]
    public void ShorterLatencyOnTheNextSendDoesNotDoubleTheCooldown()
    {
        const double cooldown = 30, up1 = 0.2, down = 0.2, up2 = 0.05;
        var serverReadyAt = up1 + cooldown;   // 서버는 받아 처리한 때부터 센다

        // 켜짐 통지를 받은 경우: 다음 요청이 서버에 닿는 때는 서버 쿨다운이 끝난 뒤다.
        var tracker = new SelfSkillCooldown();
        var readyAt = tracker.OnSent(7, 3, readyAt: 0, now: 0, cooldown);
        if (tracker.OnEffectStart(7, now: up1 + down) is { } confirmed)
        {
            readyAt = confirmed.ReadyAt;
        }
        Assert.IsGreaterThanOrEqualTo(serverReadyAt, readyAt + up2, "다음 요청은 서버 쿨다운이 끝난 뒤에 닿는다");
        Assert.IsLessThanOrEqualTo(serverReadyAt + 1.0, readyAt, "서버가 끝난 뒤 1초 안에 보낸다");

        // 켜짐 통지를 못 받은 경우: 보낸 시각 기준 그대로라 Cooldown 거절이 온다 -- 잠시 뒤 다시 보낸다.
        tracker = new SelfSkillCooldown();
        readyAt = tracker.OnSent(7, 3, readyAt: 0, now: 0, cooldown);
        var sendAt = readyAt;
        Assert.IsTrue(SelfSkillCooldown.CanSend(false, sendAt, readyAt));
        readyAt = tracker.OnSent(7, 3, readyAt, sendAt, cooldown);
        var rejectedAt = sendAt + up2 + down;
        Assert.IsLessThan(serverReadyAt, sendAt + up2, "이 조건이면 서버가 Cooldown 으로 거절한다");
        if (tracker.OnRejected(7, SelfSkillCooldown.RejectCooldown, rejectedAt) is { } restore)
        {
            readyAt = restore.ReadyAt;
        }
        Assert.IsLessThanOrEqualTo(serverReadyAt + 1.0, readyAt, $"서버가 쓸 수 있게 된 뒤 1초 안에 다시 보낸다 (지금 {readyAt})");
        Assert.IsGreaterThan(rejectedAt, readyAt, "거절 받은 그 프레임에 다시 보내지 않는다");
    }

    // 리뷰 C1-05: 첫 칸(기본 공격)에 자기 효과(self)를 두면 서버처럼 뜨지 않는다. 둘째 칸 이후는 된다.
    [TestMethod]
    public void SelfSkillInTheBasicAttackSlotIsRejected()
    {
        var skills = SkillTable.Load(CsvTable.Load(Path.Combine(FindDataDir(), "skills.csv")));
        const string header = "id,key,name,model,hp,move_speed,skills\n";
        var bad = ClassTable.Load(CsvTable.Parse(header + "1,knight,기사,knight,150,30,7|1\n2,mage,마법사,mage,90,27,4\n", "classes.csv"));
        var ex = Assert.ThrowsExactly<InvalidDataException>(() => bad.PostLoad(skills));
        StringAssert.Contains(ex.Message, "classes.csv:2 skills 첫 기술(기본 공격)은 자기 효과(self)일 수 없다: 7");

        var good = ClassTable.Load(CsvTable.Parse(header + "1,knight,기사,knight,150,30,1|7\n2,mage,마법사,mage,90,27,4|7\n", "classes.csv"));
        good.PostLoad(skills);
        Assert.AreEqual((byte)7, good.Rows[1].Skills[1].Id);
    }

    private static string FindDataDir()
    {
        for (var dir = new DirectoryInfo(AppContext.BaseDirectory); dir is not null; dir = dir.Parent)
        {
            var data = Path.Combine(dir.FullName, "Shared", "Data");
            if (File.Exists(Path.Combine(data, "skills.csv")) && File.Exists(Path.Combine(data, "classes.csv")))
            {
                return data;
            }
        }

        throw new InvalidOperationException("Shared/Data/skills.csv 를 찾지 못했다");
    }
}

/// <summary>
/// 일반 기술의 예상 쿨다운(<see cref="AttackCooldown"/>). 3차 리뷰 C1-01: 클라이언트·봇은 보낸 시각부터, 서버는 받아 처리한 시각부터 세므로
/// 이번 요청의 지연이 앞 요청보다 짧으면 서버가 Cooldown 으로 거절한다. 그 공격을 쿨다운 하나 내내 버리지 않고 잠시 뒤 다시 보낸다.
/// </summary>
[TestClass]
public sealed class AttackCooldownTests
{
    private const byte RejectOutOfRange = 5;
    private static readonly SkillSpec Slash = new(1, "knight_slash", "베기", SkillShape.Single, true, 4, 0, 0, 0, 0, 0.6, 20, 0, 1);
    private static readonly SkillSpec Reflect = new(7, "reflect_kill", "반사 처치", SkillShape.Self, false, 0, 0, 0, 0, 0, 30, 0, 0, 1,
                                                    SkillEffect.ReflectKill, 15000);
    private static readonly SkillSpec[] Knight = [Slash, Reflect];

    // 첫 요청 지연 30ms, 다음 요청 지연 5ms: 다음 요청은 서버 쿨다운이 25ms 남았을 때 닿아 거절된다. 다음 시도는 쿨다운 하나(0.6초) 뒤가 아니라
    // 서버가 쓸 수 있게 된 직후다.
    [TestMethod]
    public void CooldownRejectionIsRetriedSoonNotAfterAWholeCooldown()
    {
        const double up1 = 0.03, up2 = 0.005, down = 0.005;
        var readyAt = new double[2];
        readyAt[0] = AttackCooldown.OnSent(0, Slash.Cooldown);
        var serverReadyAt = up1 + Slash.Cooldown;   // 서버는 받아 처리한 때부터 센다

        var sendAt = readyAt[0];
        readyAt[0] = AttackCooldown.OnSent(sendAt, Slash.Cooldown);
        Assert.IsLessThan(serverReadyAt, sendAt + up2, "이 조건이면 서버가 Cooldown 으로 거절한다");
        var rejectedAt = sendAt + up2 + down;
        if (AttackCooldown.OnRejected(Knight, readyAt, Slash.Id, SelfSkillCooldown.RejectCooldown, rejectedAt) is { } retry)
        {
            readyAt[retry.Slot] = retry.ReadyAt;
        }

        Assert.IsLessThanOrEqualTo(serverReadyAt + 0.2, readyAt[0], $"서버가 쓸 수 있게 된 뒤 0.2초 안에 다시 보낸다 (지금 {readyAt[0]:F3})");
        Assert.IsGreaterThan(rejectedAt, readyAt[0], "거절 받은 그 프레임에 다시 보내지 않는다(매 프레임 재전송 금지)");
    }

    // 다른 거절(사거리 밖 등)·자기 효과 기술(SelfSkillCooldown 이 맡는다)·모르는 기술은 고치지 않는다. 이미 더 이른 값이면 늦추지 않는다.
    [TestMethod]
    public void OnlyCooldownRejectionOfAnOrdinarySkillIsRetried()
    {
        double[] readyAt = [10.6, 40.0];
        Assert.IsNull(AttackCooldown.OnRejected(Knight, readyAt, Slash.Id, RejectOutOfRange, 10.01));
        Assert.IsNull(AttackCooldown.OnRejected(Knight, readyAt, Reflect.Id, SelfSkillCooldown.RejectCooldown, 10.01));
        Assert.IsNull(AttackCooldown.OnRejected(Knight, readyAt, 99, SelfSkillCooldown.RejectCooldown, 10.01));
        Assert.AreEqual((0, 10.01 + AttackCooldown.RetryAfterCooldown), AttackCooldown.OnRejected(Knight, readyAt, Slash.Id, SelfSkillCooldown.RejectCooldown, 10.01));

        readyAt[0] = 10.05;
        Assert.AreEqual((0, 10.05), AttackCooldown.OnRejected(Knight, readyAt, Slash.Id, SelfSkillCooldown.RejectCooldown, 10.01), "더 늦추지 않는다");
    }

    // 지연이 흔들리는(편도 1~40ms) 30초 동안 베기만 쓴다(60fps). 거절된 공격을 쿨다운 하나 내내 버리면 실제 공격이 크게 줄고, 잠시 뒤 다시 보내면
    // 쿨다운이 허락하는 수(30 / 0.6 = 50)에 가깝다.
    [TestMethod]
    public void JitteredLatencyKeepsTheAttackRateNearTheCooldown()
    {
        var (accepted, rejected) = Simulate(seconds: 30, seed: 1);
        Console.WriteLine($"accepted={accepted} rejected={rejected}");
        Assert.IsGreaterThan(0, rejected, "이 조건이면 Cooldown 거절이 생긴다(재현 조건 확인)");
        Assert.IsGreaterThanOrEqualTo(46, accepted, $"쿨다운이 허락하는 50번에 가깝다 (받아들여진 공격 {accepted}, 거절 {rejected})");
    }

    private static (int Accepted, int Rejected) Simulate(double seconds, int seed)
    {
        var random = new Random(seed);
        double Latency() => 0.001 + (random.NextDouble() * 0.039);

        var readyAt = new double[2];
        readyAt[1] = double.MaxValue;
        var toServer = new List<double>();    // 서버에 닿는 시각
        var toClient = new List<double>();    // 거절이 클라이언트에 닿는 시각
        var serverReadyAt = 0.0;
        int accepted = 0, rejected = 0;
        for (var frame = 0; frame <= seconds * 60; ++frame)
        {
            var now = frame / 60.0;
            toServer.Sort();
            foreach (var arrive in toServer.Where(arrive => arrive <= now).ToList())
            {
                toServer.Remove(arrive);
                if (arrive >= serverReadyAt)
                {
                    serverReadyAt = arrive + Slash.Cooldown;
                    accepted++;
                }
                else
                {
                    toClient.Add(arrive + Latency());
                    rejected++;
                }
            }

            foreach (var arrive in toClient.Where(arrive => arrive <= now).ToList())
            {
                toClient.Remove(arrive);
                if (AttackCooldown.OnRejected(Knight, readyAt, Slash.Id, SelfSkillCooldown.RejectCooldown, now) is { } retry)
                {
                    readyAt[retry.Slot] = retry.ReadyAt;
                }
            }

            if (now >= readyAt[0])
            {
                readyAt[0] = AttackCooldown.OnSent(now, Slash.Cooldown);
                toServer.Add(now + Latency());
            }
        }

        return (accepted, rejected);
    }
}
