// 자동 생성 — 고치지 말 것, 원본: Schema/const.yml
// 고칠 때는 원본 yml 을 고치고 scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
namespace GameClient.Net;

public static partial class Packets
{
    /// <summary>
    /// 채팅 한 줄(UTF-8 바이트). 한글은 글자당 3바이트라 약 85자다.
    /// 프레임 본문 상한(8192)을 넘으면 그 링크가 끊기므로 Zone/World/클라이언트가 함께 지킨다(이유는 ContentLimit.h 머리말).
    /// </summary>
    public const int MaxChatBytes = 256;
}

/// <summary>서버 Common 의 콘텐츠 상한(ContentLimit.h) 중 클라이언트도 쓰는 것.</summary>
public static partial class ContentLimit
{
    /// <summary>
    /// 가방 칸 수(묶음 수). 묶음이 가득 차면(kMaxItemStack) 같은 종류라도 새 묶음(새 itemId)을 만든다.
    /// 아이템 한 개는 W2ZEnterZone 에 14바이트(id 8 + 종류 2 + 개수 4)라 칸이 다 차도 300바이트 남짓이다.
    /// </summary>
    public const int MaxBagSlots = 20;
}

/// <summary>룻 줍기 상수.</summary>
public static partial class Pickup
{
    /// <summary>룻을 주울 수 있는 거리. 클라이언트도 이 안에서만 줍기를 보낸다.</summary>
    public const float Range = 3.0f;
}

public static partial class ZoneLayout
{
    /// <summary>
    /// 시야(AOI) 격자 한 칸(월드 단위, Zone AoiGrid::kCellSize). 원거리 사거리(20)보다 크다 -- 때릴 수 있는 대상은 언제나
    /// 둘레 3x3(Near) 안에 있다. 존 한 변(zones.csv size)은 이 배수여야 시야 칸이 존 경계에서 잘리지 않는다.
    /// </summary>
    public const float AoiCellSize = 25.0f;
}

public partial class SkillTable
{
    /// <summary>
    /// 몬스터의 기본 공격(물기·쏘기). skills.csv 줄이 아니라 몬스터마다 monsters.csv 의 range·cooldown_ms·damage 다.
    /// 통지의 기술 번호로 이 값이 가고, 클라이언트는 "몬스터 공격"으로 그린다. skills.csv 의 id 는 이 값을 쓰지 않는다.
    /// </summary>
    public const byte MonsterAttackSkill = 255;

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
    /// 직업이 가질 수 있는 기술 수(classes.csv 의 skills 열). 첫 번째가 기본 공격이고, 클라이언트 단축키 1·2·3·4 가 차례로 맞는다.
    /// 4번 칸은 두 직업이 같이 쓰는 반사 처치다(2026-12-06, Docs/farming.html).
    /// </summary>
    public const int MaxSkills = 4;

    /// <summary>
    /// 직업 이동 속도의 상한(단위/초). 아래 여유들(kGhostRangeSlack·kClientLagSlack)이 "플레이어 속도 30"을 전제로 해서
    /// classes.csv 의 move_speed 가 이보다 크면 ClassTable 이 기동을 멈춘다. 올리려면 여유도 같이 다시 정한다.
    /// </summary>
    public const float MaxMoveSpeed = 30.0f;
}

/// <summary>전투 상수. 기술 수치(모양·사거리·시전·쿨다운·피해)는 skills.csv 에 있다(SkillSpec, 서버와 같은 파일).</summary>
public static partial class Skills
{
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
