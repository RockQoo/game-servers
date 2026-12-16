#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include "Server/Common/Src/Ids.h"

// 클라이언트와 같이 쓰는 전투 enum·상수는 Shared/Schema/combat.yml(칸 크기는 aoi.yml) → Gen/Combat.h 다. 여기는 서버만 쓰는 것만 둔다.
#include "Server/Common/Gen/Combat.h"

// 기술 수치는 클라이언트·봇도 같은 Shared/Data/skills.csv 에서 읽지만(미리 거르기·표시용) 판정은 언제나 서버가 한다.
namespace Common
{
    // Shared/Data/monsters.csv 의 id 열. 0 은 "없음" 예약값이다(id 는 1부터).
    using MonsterTemplateId = uint8_t;

    // Shared/Data/skills.csv 한 줄. 몬스터 기본 공격도 같은 구조체를 쓴다(monsters.csv 의 range·cooldown_ms·damage, 나머지 기본값).
    // 앞 세 필드는 순서를 바꾸지 않는다 -- 몬스터 공격·테스트가 {사거리, 쿨다운, 피해} 순서로 만든다.
    struct SkillSpec
    {
        // GetGameData().Get<Common::SkillSpec>(id)
        using Key = SkillId;

        // 직선은 폭의 반만큼 양옆으로 퍼진다
        static constexpr float kLineHalfWidthRatio = 0.5f;

        // 월드 단위(존 한 변 200). 0 이면 대상 없이 시전자 둘레(Circle + Self)
        float range{};
        int64_t cooldownMs{};
        int32_t damage{};

        SkillId id{};
        ESkillShape shape{ESkillShape::Single};
        ESkillOrigin origin{ESkillOrigin::Target};
        // Circle 반지름 / Fan 반지름 / Line 길이
        float size{};
        // Fan 전체 각(도), Chain 은 첫 대상을 찾는 앞쪽 부채꼴
        float angleDeg{};
        // Line 전체 폭
        float width{};
        // 0 이면 바로 쓴다. 시전 중 움직이면 취소. 범위 기술만(한 대상은 0)
        int64_t castMs{};
        // 0 이면 바로 맞는다. Single 은 대상을 따라가고, Line 은 직선 투사체(쏠 때 직선 위 대상을 정한다)
        float projectileSpeed{};
        // 가까운 것부터. 0 = 제한 없음
        uint8_t maxTargets{};
        // Self 만
        ESkillEffect effect{ESkillEffect::None};
        // Self 만, 쓰는 순간부터
        int64_t durationMs{};
        // MP 를 쓰는 유닛만 본다(CombatComponent::TryBeginSkill)
        int32_t mpCost{};
        // 맞은 몬스터를 옮기는 거리(+ 밀기, - 끌어당기기). CombatResolver::KnockBack
        float knockback{};
        // 동작 시작(시전 끝)에서 타격마다 닿는 시각(ms, 커지는 순서). 앞 hitCount 개만 쓴다.
        // hitCount 0 은 "동작 시작 순간 한 번"이다 -- 몬스터 기본 공격처럼 표 없이 만든 수치가 바로 맞게.
        std::array<int32_t, kMaxSkillHits> hitTimesMs{};
        uint8_t hitCount{};
        // 직선 투사체 한 타격의 개수(spreadDeg 로 퍼짐) / Chain 이 맞히는 대상 수
        uint8_t count{1};
        float spreadDeg{};
        // Chain 이 앞 대상에서 다음 대상으로 튀는 거리
        float chainRange{};
        // 시전자 이동(CombatResolver::MoveCaster). 서버는 요청 순간 옮기고 move 시각은 그리기·접촉 타격 시각 셈에만 쓴다
        ESkillMove casterMove{ESkillMove::None};
        float moveDistance{};
        int32_t moveFromMs{};
        int32_t moveToMs{};

        [[nodiscard]] constexpr size_t HitCount() const noexcept { return hitCount == 0 ? 1 : hitCount; }
        [[nodiscard]] constexpr int32_t HitTimeMs(const size_t index) const noexcept
        {
            return hitCount == 0 ? 0 : hitTimesMs[index];
        }
        // 동작 시작 순간 한 번만 맞는 기술이 아니면 대기열에서 타격 시각을 기다린다.
        [[nodiscard]] constexpr bool HasDelayedHits() const noexcept { return HitCount() > 1 || HitTimeMs(0) > 0; }

        [[nodiscard]] constexpr bool IsSelf() const noexcept { return shape == ESkillShape::Self; }
        [[nodiscard]] constexpr bool IsStraightProjectile() const noexcept
        {
            return shape == ESkillShape::Line && projectileSpeed > 0.0f;
        }
        [[nodiscard]] constexpr bool IsLunge() const noexcept
        {
            return casterMove == ESkillMove::Lunge || casterMove == ESkillMove::Charge;
        }
        [[nodiscard]] constexpr bool IsArea() const noexcept
        {
            return shape != ESkillShape::Single && shape != ESkillShape::Self;
        }
        [[nodiscard]] constexpr bool NeedsTarget() const noexcept
        {
            return !IsSelf() && !(shape == ESkillShape::Circle && origin == ESkillOrigin::Self);
        }

        // 시전자에서 닿는 가장 먼 곳(여유 전). 플레이어 기술은 kMaxPlayerAttackRange 이하여야 한다(SkillTable).
        // 원+대상은 SkillArea::AimWithinRange 가 조준점을 사거리 안으로 당긴다는 전제로 range + size 다. 직선은 끝 모서리까지(직선 투사체를
        // 퍼뜨려도 시전자에서의 거리는 같다). 연쇄는 모든 대상이 시전자에서 range 안이다.
        // 여유는 모양을 사방으로 같은 만큼 키우므로 여유를 준 모양 전체가 Reach() + 여유 안이다.
        [[nodiscard]] float Reach() const noexcept
        {
            switch (shape)
            {
            case ESkillShape::Single: return range;
            case ESkillShape::Circle: return origin == ESkillOrigin::Self ? size : range + size;
            case ESkillShape::Fan: return size;
            case ESkillShape::Line: return std::hypot(size, width * kLineHalfWidthRatio);
            case ESkillShape::Chain: return range;
            case ESkillShape::Self: return 0.0f;
            }
            return range;
        }

        // 대상 0 + 그 대상 쪽 aimDir 로 보낼 때 distance 거리의 대상에 닿는가(C# SkillSpec.CanReachAimedAt 과 같다).
        // 원+대상은 서버가 원 중심을 그 방향 range 앞에 두므로 Reach() 안이어도 가까우면 빗나간다.
        [[nodiscard]] bool CanReachAimedAt(const float distance, const float slack) const noexcept
        {
            return shape == ESkillShape::Circle && origin == ESkillOrigin::Target
                ? std::abs(distance - range) <= size + slack
                : distance <= Reach() + slack;
        }
    };

    // 플레이어는 같은 자리, 몬스터는 처음 자리에서 일어난다.
    inline constexpr int64_t kPlayerRespawnMs = 3000;
}
