#pragma once

#include "Server/Common/Src/Combat.h"
#include "Server/Common/Src/Packet/ZonePackets.h"

// 범위 기술 한 번의 모양(원·부채꼴·직선)을 바닥에 놓은 것. 시전 시작 때 시전자 위치와 조준점(대상 위치)으로 정하고,
// 판정(시전이 끝날 때)까지 그대로 둔다 -- 그사이 대상이 움직이면 피할 수 있다. 존·유닛을 모르는 계산만이라 경계값을 바로 시험한다.
//
//   Circle  중심 = 시전자(origin self) 또는 조준점(origin target), 반지름 size
//   Fan     꼭짓점 = 시전자, 조준점 쪽으로 반지름 size, 전체 각 angleDeg
//   Line    시작 = 시전자, 조준점 쪽으로 길이 size, 전체 폭 width
//
// 여유(slack)는 모양을 사방으로 그만큼 키운다(지연 여유·고스트 여유, Common/Combat.h). 부채꼴은 반지름 + 여유 안이면서 각 안이거나
// 양쪽 변(길이 size 선분)에서 여유 안이면 안이다. 직선은 직사각형까지의 거리가 여유 이하면 안이다(모서리는 둥글다).
// 그래서 여유를 준 모양 전체가 시전자에서 SkillSpec::Reach() + 여유 안이고, 범위 대상 찾기를 시전자 Near 로 끝낼 수 있다(리뷰 R1·R3).
struct SkillArea final
{
    Common::ESkillShape shape{Common::ESkillShape::Circle};
    Common::Position origin{};     // 원 중심 / 부채꼴 꼭짓점 / 직선 시작
    float dirX{1.0f};              // 조준 방향(길이 1). 시전자와 조준점이 겹치면 +x
    float dirY{0.0f};
    float size{};
    float halfAngleRad{};          // 부채꼴 반각
    float halfWidth{};             // 직선 반폭

    // 조준점을 시전자에서 사거리(spec.range) 안으로 당긴다(방향은 그대로). 플레이어 조준은 사거리 + 지연 여유(+ 고스트 여유)까지
    // 받아 주는데, 원+대상의 중심이 그만큼 멀어지면 모양에 다시 여유를 줄 때 Reach() + 여유를 넘어 시전자 Near 밖까지 덮는다(리뷰 R1).
    // 조준한 대상은 중심에서 여유 안이라 그대로 맞는다. 부채꼴·직선은 방향만 쓰므로 바뀌지 않는다.
    [[nodiscard]] static Common::Position AimWithinRange(const Common::SkillSpec& spec, const Common::Position caster,
                                                         const Common::Position aim) noexcept;

    // aim 은 AimWithinRange 를 거쳐 쓴다(이미 당긴 값이어도 같다).
    [[nodiscard]] static SkillArea For(const Common::SkillSpec& spec, const Common::Position caster, const Common::Position aim) noexcept;

    [[nodiscard]] bool Contains(const Common::Position point, const float slack) const noexcept;

    // 가까운 것부터 고를 때의 기준점(원 중심, 부채꼴 꼭짓점, 직선 시작)까지의 거리.
    [[nodiscard]] float DistanceFromOrigin(const Common::Position point) const noexcept
    {
        return std::hypot(point.x - origin.x, point.y - origin.y);
    }
};
