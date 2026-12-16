#pragma once

#include "Server/Common/Src/Combat.h"
#include "Server/Common/Src/Packet/ZonePackets.h"

// 시전 시작 때 정하고 판정까지 그대로 둔다(그사이 대상이 움직이면 피할 수 있다). 존·유닛을 모르는 계산만이라 경계값을 바로 시험한다.
// 여유(slack)는 모양을 사방으로 같은 만큼 키운다(부채꼴은 변까지 거리, 직선은 직사각형까지 거리 -- 모서리가 둥글다).
// 그래서 여유를 준 모양 전체가 시전자에서 SkillSpec::Reach() + 여유 안이고, 범위 대상 찾기를 시전자 Near 로 끝낼 수 있다.
struct SkillArea final
{
    Common::ESkillShape shape{Common::ESkillShape::Circle};
    // 원 중심 / 부채꼴 꼭짓점 / 직선 시작
    Common::Position origin{};
    // 조준 방향(길이 1). 시전자와 조준점이 겹치면 +x
    float dirX{1.0f};
    float dirY{0.0f};
    float size{};
    // 부채꼴 반각
    float halfAngleRad{};
    // 직선 반폭
    float halfWidth{};

    // 조준은 사거리 + 여유까지 받아 주지만 원+대상의 중심이 그만큼 멀어지면 모양에 여유가 두 번 붙어 시전자 Near 밖까지 덮는다.
    // 당겨도 조준한 대상은 중심에서 여유 안이라 그대로 맞는다. 부채꼴·직선은 방향만 쓰므로 바뀌지 않는다.
    [[nodiscard]] static Common::Position AimWithinRange(const Common::SkillSpec& spec, const Common::Position caster,
                                                         const Common::Position aim) noexcept;

    // aim 은 AimWithinRange 를 거쳐 쓴다(이미 당긴 값이어도 같다).
    [[nodiscard]] static SkillArea For(const Common::SkillSpec& spec, const Common::Position caster,
                                       const Common::Position aim) noexcept;

    // 조준 방향만 radians 만큼 돌린 사본(직선 투사체 여러 개의 퍼짐).
    [[nodiscard]] SkillArea Rotated(const float radians) const noexcept;

    // 공격 요청의 보는 방향: 숫자이고(NaN·무한 아님) 길이가 1 에서 Common::kAimDirectionTolerance 안.
    [[nodiscard]] static bool IsUnitDirection(const Common::Direction direction) noexcept;

    [[nodiscard]] bool Contains(const Common::Position point, const float slack) const noexcept;

    [[nodiscard]] float DistanceFromOrigin(const Common::Position point) const noexcept
    {
        return std::hypot(point.x - origin.x, point.y - origin.y);
    }
};
