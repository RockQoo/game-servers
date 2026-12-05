#pragma once

#include <cstddef>
#include <cstdint>

// 전투 계약. 기술 번호와 거절 이유는 와이어에 실리고, 기술 수치(직업 기본 공격)는 클라이언트도 같은 csv 에서 읽는다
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
        float range{};          // 월드 단위. 존 한 변이 200
        int64_t cooldownMs{};
        int32_t damage{};

        // 판정(1단계)에서 적용(2단계)까지 기다리는 시간. 0 이면 다음 존 틱에 들어간다. 시전 시간이 있는
        // 기술이 생기면 이 값만 준다(서버 전용이라 클라이언트 수치와 맞출 필요가 없다).
        int64_t hitDelayMs{};
    };

    // 기술 종류 수(ESkill 값 개수). 유닛마다 기술별 쿨다운 칸이 이만큼이다(CombatComponent).
    inline constexpr size_t kSkillCount = 2;

    // 플레이어 기술 수치는 코드가 아니라 직업마다 Data/classes.csv 의 기본 공격 열(attack·attack_range·attack_cooldown_ms·
    // attack_damage)에 있다(Zone ClassTable, 클라이언트 ClassTable.cs 가 같은 파일을 읽는다). 몬스터는 monsters.csv.
    // 직업 이동 속도의 상한(단위/초). 아래 고스트 여유(kGhostRangeSlack)가 "플레이어 속도 30 x 0.1초"를 전제로 해서
    // classes.csv 의 move_speed 가 이보다 크면 ClassTable 이 기동을 멈춘다. 올리려면 여유도 같이 다시 정한다.
    inline constexpr float kMaxPlayerMoveSpeed = 30.0f;

    // 경계 너머 대상(고스트)을 때릴 때 사거리에 더하는 여유. 고스트 위치는 보낸 존의 틱 끝 값이고 받는 존의 다음 틱에 격자에
    // 반영되므로, 판정 순간까지 최대 약 두 틱(100ms) 늦다. 플레이어 속도 30 x 0.1초 = 3. 링크 지연(한 PC 평균 0.1ms)은 뺐다 --
    // 서버를 다른 PC로 나누면 다시 정한다. 결정 기록: Docs/zone-boundary-combat.html ②.
    inline constexpr float kGhostRangeSlack = 3.0f;

    // 플레이어 사거리 상한(ClassTable 이 기동 때 막는다). 맞힌 통지(죽이지 않은 한 방)는 대상 둘레 Near(3x3)에만 가므로, 상한은
    // 판정 순간 공격자가 대상과 같은 칸이거나 이웃 칸이게 잡았다: 축 거리가 시야 한 칸(25, Zone AoiGrid::kCellSize) 이하면 칸 차이가
    // 1 이하이고, 경계 너머 대상은 사거리 + 여유(kGhostRangeSlack)까지 받으므로 상한 = 25 - 3 = 22. 둘레의 다른 사람이 공격자를 보는
    // 범위(Near)와 맞힌 범위를 맞추는 값이다.
    //   예) 상한이 25 였을 때: 대상 x 99.5(칸 75~100), 공격자 x 127.4(칸 125~150) = 거리 27.9 <= 25 + 3 이라 판정은 통과하고,
    //       칸 차이가 2 라 공격자는 Far 였다(BoundaryCombatTest, 리뷰 C1-01).
    // 공격자 본인의 자기 피격 통지는 이 상한에 기대지 않는다. 통지 받는 사람은 통지 순간(경계 너머면 판정 3~4틱 뒤) 위치로 고르므로
    // 판정 뒤 물러나면 Near 밖일 수 있어, Zone::NotifyAttack 이 때린 플레이어 본인에게 따로 보낸다(리뷰 2차 C1-01). 경계 너머는 그 사이
    // 대상 고스트가 공격자 존에서 사라지면(대상이 띠를 떠남) 통지가 오지 않는다. 판정 뒤 공격자가 대상 존이나 대상이 고스트로 보이는
    // 옆 존으로 옮겨 갔으면 그 존이 본인에게 보내고, 통지 순간 존 이동 중이거나 그런 존 어디에도 없으면 본인 통지는 없다(타격은 들어간다).
    // Zone.cpp 의 static_assert 가 "상한 + 여유 <= 칸 크기"를 묶는다. 여유를 바꾸면 이 값도 같이 바뀐다.
    inline constexpr float kMaxPlayerAttackRange = 25.0f - kGhostRangeSlack;

    enum class EAttackReject : uint8_t
    {
        UnknownSkill = 1,    // 모르는 기술이거나 그 직업의 기본 공격이 아니다(기사의 원거리 등)
        AttackerDead = 2,
        NoTarget = 3,        // 이 존에 없거나 자기 자신
        TargetDead = 4,
        OutOfRange = 5,
        Cooldown = 6,
    };

    // 죽은 뒤 제자리에서 다시 일어나기까지. 플레이어는 같은 자리, 몬스터는 처음 자리다.
    inline constexpr int64_t kPlayerRespawnMs = 3000;
}
