// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/combat.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
namespace GameClient.Net;

/// <summary>와이어에 실리는 유닛 종류(Z2CUnitAppear). Zone 의 Unit::EType 과 값이 같다.</summary>
public enum UnitKind : byte
{
    Player = 0,
    Monster = 1,
    /// <summary>바닥에 떨어진 골드·아이템. 주우면(또는 시간이 지나면) 사라진다</summary>
    Loot = 2,
}

/// <summary>
/// 범위 모양. 한 대상(Single)은 고른 대상 하나, 나머지는 모양 안의 대상 여럿(CombatResolver::RequestArea).
///   Circle  중심에서 반지름 size 안. 중심은 origin(시전자 자신 또는 시전 시작 때의 대상 위치)
///   Fan     시전자에서 대상 쪽으로 반지름 size, 전체 각 angleDeg 의 부채꼴
///   Line    시전자에서 대상 쪽으로 길이 size, 폭 width 의 직사각형
///   Self    시전자 자신에게 거는 효과(effect) 또는 점멸(caster_move blink). 대상·범위·피해가 없다(반사 처치 -- Docs/farming.html)
///   Chain   연쇄: 보는 방향 부채꼴(range, angleDeg) 안 가장 가까운 대상에서 chainRange 안 다음 대상으로 count 번(같은 대상 두 번 없음).
///           모든 대상은 시전자에서 range 안이다(시전자 Near 로 찾는다)
/// </summary>
public enum SkillShape : byte
{
    Single = 0,
    Circle = 1,
    Fan = 2,
    Line = 3,
    Self = 4,
    Chain = 5,
}

/// <summary>
/// 기술이 시전자를 옮기는 방식(skills.csv caster_move). 서버가 요청 순간 옮기고(넉백과 같은 MoveComponent::ForcePosition, 보정 기다림 Knocked)
/// 둘레에 Z2CSkillNotify Move(aimAt = 도착 자리)를 보낸다. 본인 클라이언트·봇은 그 좌표를 바로 되보내야 이동이 다시 받아들여진다.
/// 존 밖으로는 옮기지 않는다(존 끝에서 멈춘다 -- 존 이동은 걸어서만).
/// </summary>
public enum SkillMove : byte
{
    None = 0,
    /// <summary>보는 방향으로 move_distance 만큼 돌진(동작 move_from_ms~move_to_ms 동안 그린다). 앞 대상에 닿으면(LungeContactDistance) 그 앞에서 멈춘다</summary>
    Lunge = 1,
    /// <summary>Lunge 와 같고, 돌진 중 대상에 닿으면 첫 타격을 닿는 순간으로 당긴다(방패 돌진)</summary>
    Charge = 2,
    /// <summary>보는 방향으로 move_distance 앞에 순간 이동(판정 없음, self 모양). move_from_ms 에 사라졌다 나타난다(그리기만)</summary>
    Blink = 3,
}

/// <summary>자기 효과 기술(Self)이 거는 효과. 지속 시간은 SkillSpec::durationMs.</summary>
public enum SkillEffect : byte
{
    /// <summary>효과 없음(피해 기술)</summary>
    None = 0,
    /// <summary>켜져 있는 동안 나를 때린 이 존의 몬스터는 그 즉시 죽고 처치자는 나다. 그 한 방의 피해는 받지 않는다</summary>
    ReflectKill = 1,
}

/// <summary>원의 중심. 부채꼴·직선은 늘 시전자(Self)에서 대상 쪽이다. C# 은 csv 행(SkillRow)만 이 열거형이고 공개 타입 SkillSpec 은 bool(IsOriginTarget)로 든다.</summary>
public enum SkillOrigin : byte
{
    /// <summary>시전자 둘레. 대상이 없어도 쓴다(보스 광역)</summary>
    Self = 0,
    /// <summary>시전 시작 때 대상이 서 있던 자리(그 뒤 대상이 움직여도 중심은 그대로 -- 피할 수 있다)</summary>
    Target = 1,
}

/// <summary>공격 거절 이유(Z2CAttackRejected). 0 은 쓰지 않는다.</summary>
public enum AttackReject : byte
{
    /// <summary>모르는 기술이거나 그 직업의 기술이 아니다(기사가 마법사 기술을 보냄 등)</summary>
    UnknownSkill = 1,
    AttackerDead = 2,
    /// <summary>이 존에 없거나 자기 자신</summary>
    NoTarget = 3,
    TargetDead = 4,
    OutOfRange = 5,
    Cooldown = 6,
    /// <summary>다른 기술을 시전하는 중이다</summary>
    Casting = 7,
    /// <summary>MP 가 기술의 mp_cost 보다 적다(skills.csv). 쿨다운은 쓰지 않는다</summary>
    NotEnoughMp = 8,
    /// <summary>조준 방향(C2ZAttack aimDir)이 숫자가 아니거나(NaN·무한) 길이가 1 이 아니다(AimDirectionTolerance 밖). 쿨다운은 쓰지 않는다</summary>
    BadAim = 9,

    // 예약(쓰지 않는 값, 재사용 금지): 0
}

/// <summary>시전·투사체 통지(Z2CSkillNotify)의 단계. 결과(피해)는 따로 Z2CAttackNotify 로 온다.</summary>
public enum SkillPhase : byte
{
    /// <summary>시전을 시작했다. durationMs = 시전 시간. 끝나면 판정한다(취소되지 않으면)</summary>
    CastStart = 0,
    /// <summary>시전이 취소됐다(움직임·죽음·존 이동). 판정하지 않는다. 동작 중(Swing 뒤) 쓰러지거나 존을 옮겨 남은 타격을 멈춰도 같은 통지다</summary>
    CastCancel = 1,
    /// <summary>투사체가 떠났다. durationMs = 날아가는 시간. 닿을 때 판정한다</summary>
    Launch = 2,
    /// <summary>자기 효과(Self 기술)가 켜졌다. durationMs = 지속 시간. 끄는 통지는 없다(시간이 지나거나 존을 옮기면 꺼진다)</summary>
    EffectStart = 3,
    /// <summary>
    /// 공격 동작을 시작했다(시전이 끝났거나 시전 없는 기술). durationMs = 첫 타격까지. 첫 타격 시각(skills.csv hit_times_ms)이 0 보다 클 때만 온다 --
    /// 0 이면 결과(Z2CAttackNotify)가 곧 오므로 둘레는 결과를 받고 동작을 튼다. 타격마다 결과가 따로 온다
    /// </summary>
    Swing = 4,
    /// <summary>
    /// 기술이 시전자를 옮겼다(돌진·점멸, skills.csv caster_move). casterAt = 출발, aimAt = 도착, durationMs = 동작 시작부터 이동이 끝나는 때(move_to_ms).
    /// 서버는 이미 도착 자리로 옮겼다. 시전자 본인은 aimAt 을 바로 되보낸다(넉백 knockTo 와 같다)
    /// </summary>
    Move = 5,
}

/// <summary>룻 줍기 상수.</summary>
public static partial class Pickup
{
    /// <summary>룻을 주울 수 있는 거리. 클라이언트도 이 안에서만 줍기를 보낸다.</summary>
    public const float Range = 3.0f;
}

public partial class SkillTable
{
    /// <summary>
    /// 몬스터의 기본 공격(물기·쏘기). skills.csv 줄이 아니라 몬스터마다 monsters.csv 의 range·cooldown_ms·damage 다.
    /// 통지의 기술 번호로 이 값이 가고, 클라이언트는 "몬스터 공격"으로 그린다. skills.csv 의 id 는 이 값을 쓰지 않는다.
    /// </summary>
    public const byte MonsterAttackSkill = 255;

    /// <summary>
    /// 기술 하나가 때리는 타격 시각 수의 상한(skills.csv hit_times_ms). 타격마다 그때 모양 안 대상을 다시 찾아 판정한다
    /// (서버는 고정 크기 배열로 들어 시전 대기열이 할당 없이 복사된다).
    /// </summary>
    public const int MaxHits = 8;

    /// <summary>
    /// 플레이어 기술이 닿는 곳의 상한(SkillTable 이 기동 때 막는다, SkillSpec::Reach()). 맞힌 통지(죽이지 않은 한 방)는 대상 둘레
    /// Near(3x3)에만 가므로, 상한은 판정 순간 공격자가 대상과 같은 칸이거나 이웃 칸이게 잡았다: 축 거리가 시야 한 칸(25) 이하면
    /// 칸 차이가 1 이하이고, 경계 너머 대상은 + 고스트 여유, 플레이어 공격은 + 지연 여유까지 받으므로 상한 = 25 - 3 - 1.5 = 20.5.
    /// 둘레의 다른 사람이 공격자를 보는 범위(Near)와 맞힌 범위를 맞추는 값이다. 범위 기술의 대상 찾기도 시전자 Near 만 보면 된다.
    ///   예) 여유가 사거리 상한에 들지 않았을 때(상한 25): 대상 x 99.5(칸 75~100), 공격자 x 127.4(칸 125~150) = 거리 27.9 &lt;= 25 + 3
    ///       이라 판정은 통과하고, 칸 차이가 2 라 공격자는 Far 였다(BoundaryCombatTest, 리뷰 C1-01).
    /// 공격자 본인의 자기 피격 통지는 이 상한에 기대지 않는다. 통지 받는 사람은 통지 순간(경계 너머면 판정 3~4틱 뒤) 위치로 고르므로
    /// 판정 뒤 물러나면 Near 밖일 수 있어, Zone::NotifyAttack 이 때린 플레이어 본인에게 따로 보낸다(리뷰 2차 C1-01). 경계 너머는 그 사이
    /// 대상 고스트가 공격자 존에서 사라지면(대상이 띠를 떠남) 통지가 오지 않는다. 판정 뒤 공격자가 대상 존이나 대상이 고스트로 보이는
    /// 옆 존으로 옮겨 갔으면 그 존이 본인에게 보내고, 통지 순간 존 이동 중이거나 그런 존 어디에도 없으면 본인 통지는 없다(타격은 들어간다).
    /// Zone.cpp 의 static_assert 가 "상한 + 여유 둘 &lt;= 칸 크기"를 묶는다. 여유를 바꾸면 이 값도 같이 바뀐다.
    /// </summary>
    public const float MaxReach = ZoneLayout.AoiCellSize - Skills.GhostRangeSlack - Skills.ClientLagSlack;
}

public partial class ClassTable
{
    /// <summary>
    /// 직업이 가진 퀵슬롯 기술 수의 상한(classes.csv 의 skills 열, 기본 공격 제외). 퀵슬롯 1~0 중 5·6 은 물약이라 기술 칸은 8개이고,
    /// 나머지는 기술 창에서 바꿔 끼운다(클라이언트). 반사 처치(7)는 기사·마법사가 같이 쓰는 부하용 기술이다(Docs/farming.html).
    /// </summary>
    public const int MaxSkills = 12;

    /// <summary>
    /// 기본 공격(좌클릭) 연타 단계 수의 상한(classes.csv 의 basic_skills 열). 앞 동작이 끊을 수 있게 된 뒤 잠깐 안에 다시 누르면 다음 단계다(클라이언트가 고른다).
    /// 서버는 순서를 강제하지 않고 단계마다 쿨다운만 본다(한 단계만 되풀이해도 연타보다 세지 않게 쿨다운을 잡는다, skills.csv 머리말).
    /// </summary>
    public const int MaxBasicSkills = 3;

    /// <summary>
    /// 직업 이동 속도의 상한(단위/초). 아래 여유들(kGhostRangeSlack·kClientLagSlack)이 "플레이어 속도 30"을 전제로 해서
    /// classes.csv 의 move_speed 가 이보다 크면 ClassTable 이 기동을 멈춘다. 올리려면 여유도 같이 다시 정한다.
    /// </summary>
    public const float MaxMoveSpeed = 30.0f;
}

/// <summary>전투 상수. 기술 수치(모양·사거리·시전·쿨다운·피해)는 skills.csv 에 있다(SkillSpec, 서버와 같은 파일).</summary>
public static partial class Skills
{
    /// <summary>연쇄(Chain) 기술이 다음 대상으로 튈 때마다 늦어지는 시간. 첫 대상은 타격 시각에 맞는다</summary>
    public const long ChainStepMs = 100;

    /// <summary>연쇄가 한 번 튈 때마다 피해에 곱하는 값(첫 대상 100%, 다음 80%, 64% ... 반올림)</summary>
    public const float ChainDamageFalloff = 0.8f;

    /// <summary>
    /// 돌진(Lunge·Charge)이 앞 대상에 닿았다고 보는 중심 사이 거리(시전자 반지름 + 대상 반지름 + 틈, 샌드박스 0.4 + 0.5 + 0.35m x 4).
    /// 보는 방향으로 이 폭 안의 대상 중 가장 앞 것 이 거리 앞에서 멈춘다
    /// </summary>
    public const float LungeContactDistance = 5.0f;

    /// <summary>
    /// 공격 요청의 조준 방향(C2ZAttack aimDir)은 길이 1 이어야 한다. 이 차이까지 받고 넘으면 BadAim 으로 거절한다(NaN·무한·0 벡터 포함).
    /// 클라이언트·봇은 보내기 전에 정규화한다.
    /// </summary>
    public const float AimDirectionTolerance = 0.01f;

    /// <summary>
    /// 경계 너머 대상(고스트)을 때릴 때 사거리에 더하는 여유. 고스트 위치는 보낸 존의 틱 끝 값이고 받는 존의 다음 틱에 격자에
    /// 반영되므로, 판정 순간까지 최대 약 두 틱(100ms) 늦다. 플레이어 속도 30 x 0.1초 = 3. 링크 지연(한 PC 평균 0.1ms)은 뺐다 --
    /// 서버를 다른 PC로 나누면 다시 정한다. 결정 기록: Docs/zone-boundary-combat.html ②.
    /// </summary>
    public const float GhostRangeSlack = 3.0f;

    /// <summary>
    /// 클라이언트가 보낸 공격(플레이어)의 판정 여유. 클라이언트가 보는 남의 위치는 서버 틱 끝 값이라 최대 한 틱(50ms) 늦다.
    /// 플레이어 속도 30 x 0.05초 = 1.5. 왕복 지연(한 PC 1ms 안팎)은 뺐다 -- 고스트 여유와 같은 근거, 같은 단위다.
    /// 사거리(한 대상)와 범위 안 판정(여럿) 모두에 더한다. 몬스터는 서버 위치로 바로 판정하므로 여유가 없다.
    /// 결정 기록: Docs/combat-sync.html.
    /// </summary>
    public const float ClientLagSlack = ClassTable.MaxMoveSpeed * 0.05f;

    /// <summary>
    /// 시전 중 이만큼 넘게 움직이면 취소한다. 서 있어도 클라이언트가 1초마다 같은 좌표를 다시 보내므로(하트비트) 0 이 아니라
    /// 부동소수 오차를 넘는 작은 값으로 둔다.
    /// </summary>
    public const float CastMoveTolerance = 0.25f;
}
