#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>

#include "Server/Common/Src/Ids.h"

// 전투 계약. 기술 번호·모양·거절 이유는 와이어에 실리고, 기술 수치는 클라이언트·봇도 같은 Data/skills.csv 에서 읽는다
// (자동 공격·봇이 "사거리 안인가"를 미리 거르고, 시전 표시·투사체를 그린다). 판정은 언제나 서버가 한다.
namespace Common
{
    // 와이어에 실리는 유닛 종류(Z2CUnitAppear). Zone 의 Unit::EType 과 값이 같다.
    enum class EUnitKind : uint8_t
    {
        Player = 0,
        Monster = 1,
        Loot = 2,      // 바닥에 떨어진 골드·아이템. 주우면(또는 시간이 지나면) 사라진다
    };

    // 룻을 주울 수 있는 거리. 클라이언트도 이 안에서만 줍기를 보낸다.
    inline constexpr float kPickupRange = 3.0f;

    // 몬스터 종류 번호. 데이터 테이블 Data/monsters.csv 의 id 열이고, 출현 통지(UnitAppearInfo::variant)에 실려
    // 클라이언트가 같은 csv 에서 모델·이름을 고른다. 0 은 "없음" 예약값이다(id 는 1부터).
    using MonsterTemplateId = uint8_t;

    // 몬스터의 기본 공격(물기·쏘기). skills.csv 줄이 아니라 몬스터마다 monsters.csv 의 range·cooldown_ms·damage 다.
    // 통지의 기술 번호로 이 값이 가고, 클라이언트는 "몬스터 공격"으로 그린다. skills.csv 의 id 는 이 값을 쓰지 않는다.
    inline constexpr SkillId kMonsterAttackSkill{255};

    // 범위 모양. 한 대상(Single)은 고른 대상 하나, 나머지는 모양 안의 대상 여럿(CombatResolver::RequestArea).
    //   Circle  중심에서 반지름 size 안. 중심은 origin(시전자 자신 또는 시전 시작 때의 대상 위치)
    //   Fan     시전자에서 대상 쪽으로 반지름 size, 전체 각 angleDeg 의 부채꼴
    //   Line    시전자에서 대상 쪽으로 길이 size, 폭 width 의 직사각형
    //   Self    시전자 자신에게 거는 효과(effect). 대상·범위·피해가 없다(반사 처치 -- Docs/farming.html)
    enum class ESkillShape : uint8_t
    {
        Single = 0,
        Circle = 1,
        Fan = 2,
        Line = 3,
        Self = 4,
    };

    // 자기 효과 기술(Self)이 거는 효과. 지속 시간은 SkillSpec::durationMs.
    enum class ESkillEffect : uint8_t
    {
        None = 0,          // 효과 없음(피해 기술)
        ReflectKill = 1,   // 켜져 있는 동안 나를 때린 이 존의 몬스터는 그 즉시 죽고 처치자는 나다. 그 한 방의 피해는 받지 않는다
    };

    // 원의 중심. 부채꼴·직선은 늘 시전자(Self)에서 대상 쪽이다.
    enum class ESkillOrigin : uint8_t
    {
        Self = 0,     // 시전자 둘레. 대상이 없어도 쓴다(보스 광역)
        Target = 1,   // 시전 시작 때 대상이 서 있던 자리(그 뒤 대상이 움직여도 중심은 그대로 -- 피할 수 있다)
    };

    // 기술 하나의 수치. Data/skills.csv 한 줄(서버 Zone SkillTable, 클라이언트·봇 SkillTable.cs 가 같은 파일을 읽는다).
    // 몬스터 기본 공격도 같은 구조체를 쓴다(monsters.csv 의 range·cooldown_ms·damage, 나머지는 기본값 = 즉시 한 대상).
    //
    // 앞 세 필드는 순서를 바꾸지 않는다 -- 몬스터 공격·테스트가 {사거리, 쿨다운, 피해} 순서로 만든다.
    struct SkillSpec
    {
        using Key = SkillId;   // GetGameData().Get<Common::SkillSpec>(id)

        float range{};          // 대상까지 사거리(월드 단위, 존 한 변이 200). 0 이면 대상 없이 시전자 둘레(Circle + Self)
        int64_t cooldownMs{};
        int32_t damage{};

        SkillId id{};
        ESkillShape shape{ESkillShape::Single};
        ESkillOrigin origin{ESkillOrigin::Target};
        float size{};           // Circle 반지름 / Fan 반지름 / Line 길이
        float angleDeg{};       // Fan 전체 각(도)
        float width{};          // Line 전체 폭
        int64_t castMs{};       // 시전 시간. 0 이면 바로 쓴다. 시전 중 움직이면 취소된다. 범위 기술만(한 대상은 0, 리뷰 C1-03)
        float projectileSpeed{};   // 0 이면 바로 맞는다. 아니면 거리 / 속도 뒤에 맞는다(Single 만, 대상을 따라간다)
        uint8_t maxTargets{};   // 범위 기술이 한 번에 맞히는 최대 수(가까운 것부터). 0 = 제한 없음(몬스터 광역 테스트)
        ESkillEffect effect{ESkillEffect::None};   // 자기 효과 기술(Self)만. 나머지는 None
        int64_t durationMs{};   // 효과 지속 시간(Self 만, 쓰는 순간부터)

        [[nodiscard]] constexpr bool IsSelf() const noexcept { return shape == ESkillShape::Self; }
        [[nodiscard]] constexpr bool IsArea() const noexcept { return shape != ESkillShape::Single && shape != ESkillShape::Self; }
        [[nodiscard]] constexpr bool NeedsTarget() const noexcept
        {
            return !IsSelf() && !(shape == ESkillShape::Circle && origin == ESkillOrigin::Self);
        }

        // 시전자에서 이 기술이 닿는 가장 먼 곳(여유 전). 플레이어 기술은 kMaxPlayerAttackRange 이하여야 한다(SkillTable).
        // 원+대상은 조준점이 사거리 안이다(조준이 지연 여유만큼 멀어도 SkillArea::AimWithinRange 가 사거리 안으로 당긴다, 리뷰 R1).
        // 직선은 끝 모서리(길이, 반폭)까지 닿는다(리뷰 R3). 여유는 모양을 사방으로 같은 만큼 키우므로(모서리는 둥글게) 여유를 준
        // 모양 전체가 시전자에서 Reach() + 여유 안이다.
        [[nodiscard]] float Reach() const noexcept
        {
            switch (shape)
            {
            case ESkillShape::Single: return range;
            case ESkillShape::Circle: return origin == ESkillOrigin::Self ? size : range + size;
            case ESkillShape::Fan: return size;
            case ESkillShape::Line: return std::hypot(size, width * 0.5f);
            case ESkillShape::Self: return 0.0f;
            }
            return range;
        }
    };

    // 직업이 가질 수 있는 기술 수(classes.csv 의 skills 열). 첫 번째가 기본 공격이고, 클라이언트 단축키 1·2·3·4 가 차례로 맞는다.
    // 4번 칸은 두 직업이 같이 쓰는 반사 처치다(2026-12-06, Docs/farming.html).
    inline constexpr size_t kMaxClassSkills = 4;

    // 직업 이동 속도의 상한(단위/초). 아래 여유들(kGhostRangeSlack·kClientLagSlack)이 "플레이어 속도 30"을 전제로 해서
    // classes.csv 의 move_speed 가 이보다 크면 ClassTable 이 기동을 멈춘다. 올리려면 여유도 같이 다시 정한다.
    inline constexpr float kMaxPlayerMoveSpeed = 30.0f;

    // 경계 너머 대상(고스트)을 때릴 때 사거리에 더하는 여유. 고스트 위치는 보낸 존의 틱 끝 값이고 받는 존의 다음 틱에 격자에
    // 반영되므로, 판정 순간까지 최대 약 두 틱(100ms) 늦다. 플레이어 속도 30 x 0.1초 = 3. 링크 지연(한 PC 평균 0.1ms)은 뺐다 --
    // 서버를 다른 PC로 나누면 다시 정한다. 결정 기록: Docs/zone-boundary-combat.html ②.
    inline constexpr float kGhostRangeSlack = 3.0f;

    // 클라이언트가 보낸 공격(플레이어)의 판정 여유. 클라이언트가 보는 남의 위치는 서버 틱 끝 값이라 최대 한 틱(50ms) 늦다.
    // 플레이어 속도 30 x 0.05초 = 1.5. 왕복 지연(한 PC 1ms 안팎)은 뺐다 -- 고스트 여유와 같은 근거, 같은 단위다.
    // 사거리(한 대상)와 범위 안 판정(여럿) 모두에 더한다. 몬스터는 서버 위치로 바로 판정하므로 여유가 없다.
    // 결정 기록: Docs/combat-sync.html.
    inline constexpr float kClientLagSlack = kMaxPlayerMoveSpeed * 0.05f;

    // 플레이어 기술이 닿는 곳의 상한(SkillTable 이 기동 때 막는다, Reach()). 맞힌 통지(죽이지 않은 한 방)는 대상 둘레 Near(3x3)에만
    // 가므로, 상한은 판정 순간 공격자가 대상과 같은 칸이거나 이웃 칸이게 잡았다: 축 거리가 시야 한 칸(25, Zone AoiGrid::kCellSize)
    // 이하면 칸 차이가 1 이하이고, 경계 너머 대상은 + 고스트 여유, 플레이어 공격은 + 지연 여유까지 받으므로 상한 = 25 - 3 - 1.5 = 20.5.
    // 둘레의 다른 사람이 공격자를 보는 범위(Near)와 맞힌 범위를 맞추는 값이다. 범위 기술의 대상 찾기도 시전자 Near 만 보면 된다.
    //   예) 여유가 사거리 상한에 들지 않았을 때(상한 25): 대상 x 99.5(칸 75~100), 공격자 x 127.4(칸 125~150) = 거리 27.9 <= 25 + 3
    //       이라 판정은 통과하고, 칸 차이가 2 라 공격자는 Far 였다(BoundaryCombatTest, 리뷰 C1-01).
    // 공격자 본인의 자기 피격 통지는 이 상한에 기대지 않는다. 통지 받는 사람은 통지 순간(경계 너머면 판정 3~4틱 뒤) 위치로 고르므로
    // 판정 뒤 물러나면 Near 밖일 수 있어, Zone::NotifyAttack 이 때린 플레이어 본인에게 따로 보낸다(리뷰 2차 C1-01). 경계 너머는 그 사이
    // 대상 고스트가 공격자 존에서 사라지면(대상이 띠를 떠남) 통지가 오지 않는다. 판정 뒤 공격자가 대상 존이나 대상이 고스트로 보이는
    // 옆 존으로 옮겨 갔으면 그 존이 본인에게 보내고, 통지 순간 존 이동 중이거나 그런 존 어디에도 없으면 본인 통지는 없다(타격은 들어간다).
    // Zone.cpp 의 static_assert 가 "상한 + 여유 둘 <= 칸 크기"를 묶는다. 여유를 바꾸면 이 값도 같이 바뀐다.
    inline constexpr float kMaxPlayerAttackRange = 25.0f - kGhostRangeSlack - kClientLagSlack;

    // 시전 중 이만큼 넘게 움직이면 취소한다. 서 있어도 클라이언트가 1초마다 같은 좌표를 다시 보내므로(하트비트) 0 이 아니라
    // 부동소수 오차를 넘는 작은 값으로 둔다.
    inline constexpr float kCastMoveTolerance = 0.25f;

    enum class EAttackReject : uint8_t
    {
        UnknownSkill = 1,    // 모르는 기술이거나 그 직업의 기술이 아니다(기사가 마법사 기술을 보냄 등)
        AttackerDead = 2,
        NoTarget = 3,        // 이 존에 없거나 자기 자신
        TargetDead = 4,
        OutOfRange = 5,
        Cooldown = 6,
        Casting = 7,         // 다른 기술을 시전하는 중이다
    };

    // 시전·투사체 통지(Z2CSkillNotify)의 단계. 결과(피해)는 따로 Z2CAttackNotify 로 온다.
    enum class ESkillPhase : uint8_t
    {
        CastStart = 0,    // 시전을 시작했다. durationMs = 시전 시간. 끝나면 판정한다(취소되지 않으면)
        CastCancel = 1,   // 시전이 취소됐다(움직임·죽음·존 이동). 판정하지 않는다
        Launch = 2,       // 투사체가 떠났다. durationMs = 날아가는 시간. 닿을 때 판정한다
        EffectStart = 3,  // 자기 효과(Self 기술)가 켜졌다. durationMs = 지속 시간. 끄는 통지는 없다(시간이 지나거나 존을 옮기면 꺼진다)
    };

    // 죽은 뒤 제자리에서 다시 일어나기까지. 플레이어는 같은 자리, 몬스터는 처음 자리다.
    inline constexpr int64_t kPlayerRespawnMs = 3000;
}
