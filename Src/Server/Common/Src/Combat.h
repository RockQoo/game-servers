#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>

#include "Server/Common/Src/Ids.h"

// 클라이언트·봇과 같이 쓰는 전투 열거형(EUnitKind·ESkillShape·ESkillEffect·ESkillOrigin·EAttackReject·ESkillPhase)과
// 상수(kPickupRange·kMonsterAttackSkill·kMaxClassSkills·kMaxPlayerMoveSpeed·kGhostRangeSlack·kClientLagSlack·kMaxPlayerAttackRange·
// kCastMoveTolerance·kAoiCellSize)는 Shared/Schema/combat.yml(칸 크기는 aoi.yml)이 원본이고 Gen/Combat.h 로 생성된다(설명 주석도 생성물에 있다).
// 고칠 때는 yml 을 고치고 Scripts/codegen.ps1 을 돌린 뒤 구현한다. 여기는 서버만 쓰는 것(기술 수치 구조체 등)만 둔다.
#include "Server/Common/Gen/Combat.h"

// 전투 계약. 기술 번호·모양·거절 이유는 와이어에 실리고, 기술 수치는 클라이언트·봇도 같은 Shared/Data/skills.csv 에서 읽는다
// (자동 공격·봇이 "사거리 안인가"를 미리 거르고, 시전 표시·투사체를 그린다). 판정은 언제나 서버가 한다.
namespace Common
{
    // 몬스터 종류 번호. 데이터 테이블 Shared/Data/monsters.csv 의 id 열이고, 출현 통지(UnitAppearInfo::variant)에 실려
    // 클라이언트가 같은 csv 에서 모델·이름을 고른다. 0 은 "없음" 예약값이다(id 는 1부터).
    using MonsterTemplateId = uint8_t;

    // 기술 하나의 수치. Shared/Data/skills.csv 한 줄(서버 Zone SkillTable, 클라이언트·봇 SkillTable.cs 가 같은 파일을 읽는다).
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

    // 죽은 뒤 제자리에서 다시 일어나기까지. 플레이어는 같은 자리, 몬스터는 처음 자리다.
    inline constexpr int64_t kPlayerRespawnMs = 3000;
}
