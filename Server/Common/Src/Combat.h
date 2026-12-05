#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <utility>

// 전투 계약. 기술 번호와 거절 이유는 와이어에 실리고, 기술 수치는 클라이언트도 같은 값을 쓴다
// (자동 공격 봇이 "사거리 안인가"를 미리 거른다). 판정은 언제나 서버가 한다.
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

    enum class ESkill : uint8_t
    {
        Melee = 0,
        Ranged = 1,
    };

    struct SkillSpec
    {
        float range{};          // 월드 단위. 존 한 변이 100
        int64_t cooldownMs{};
        int32_t damage{};

        // 판정(1단계)에서 적용(2단계)까지 기다리는 시간. 0 이면 다음 존 틱에 들어간다. 시전 시간이 있는
        // 기술이 생기면 이 값만 준다(서버 전용이라 클라이언트 수치와 맞출 필요가 없다).
        int64_t hitDelayMs{};
    };

    // 근거리는 세게 자주, 원거리는 약하게 멀리. 원거리 사거리는 AOI 한 칸(25)보다 짧아서
    // 때릴 수 있는 대상은 항상 시야 안에 있다.
    inline constexpr std::array kSkills{
        SkillSpec{5.0f, 600, 20},
        SkillSpec{20.0f, 1000, 12},
    };

    [[nodiscard]] constexpr std::optional<SkillSpec> SkillOf(const ESkill skill) noexcept
    {
        const auto index = std::to_underlying(skill);
        if (index >= kSkills.size())
        {
            return std::nullopt;
        }
        return kSkills[index];
    }

    // 경계 너머 대상(고스트)을 때릴 때 사거리에 더하는 여유. 고스트 위치는 보낸 존의 틱 끝 값이고 받는 존의 다음 틱에 격자에
    // 반영되므로, 판정 순간까지 최대 약 두 틱(100ms) 늦다. 플레이어 속도 30 x 0.1초 = 3. 링크 지연(한 PC 평균 0.1ms)은 뺐다 --
    // 서버를 다른 PC로 나누면 다시 정한다. 결정 기록: Docs/zone-boundary-combat.html ②.
    inline constexpr float kGhostRangeSlack = 3.0f;

    static_assert(SkillOf(ESkill::Melee)->range < SkillOf(ESkill::Ranged)->range);
    static_assert(!SkillOf(static_cast<ESkill>(2)).has_value());

    enum class EAttackReject : uint8_t
    {
        UnknownSkill = 1,
        AttackerDead = 2,
        NoTarget = 3,        // 이 존에 없거나 자기 자신
        TargetDead = 4,
        OutOfRange = 5,
        Cooldown = 6,
    };

    inline constexpr int32_t kPlayerMaxHp = 100;

    // 죽은 뒤 제자리에서 다시 일어나기까지. 플레이어는 같은 자리, 몬스터는 처음 자리다.
    inline constexpr int64_t kPlayerRespawnMs = 3000;
}
