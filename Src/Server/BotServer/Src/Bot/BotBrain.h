#pragma once

#include "App/BotConfig.h"
#include "Server/Common/Gen/Bot.h"
#include "Server/Common/Gen/ClientZone.h"
#include "Server/Common/Src/Combat.h"

// 봇 하나의 판단(행동 트리). 오프라인 봇과 개발 봇이 같은 트리를 쓴다. 소켓·패킷을 모르는 순수 계산이라 따로 시험한다.
// 맨 위 가지 순서 = EBotState 값 순서 = 우선순위: 죽음 → 쉬기 → 줍기 → 사냥 → 이동(bot.yml).
// 매 틱 뿌리부터 다시 평가한다(Core::BehaviorTree.h): 사냥 중에 HP 가 떨어지면 다음 틱에 바로 쉬기로 넘어간다.
namespace BotBrain
{
    using Clock = std::chrono::steady_clock;

    // 봇이 지금 보는 유닛 하나. 죽은 몬스터와 사냥하지 않는 표적(ai = dummy)은 넣기 전에 뺀다.
    struct SeenUnit
    {
        Common::UnitId unitId{};
        Common::EUnitKind kind{};
        Common::Position at{};
    };

    // 틱을 넘어 남는 기억. 봇(BotAgent)이 들고 있다.
    struct Memory
    {
        size_t waypointIndex{0};
        // 지금 경로 지점을 향하기 시작한 때. 비어 있으면 첫 Think 가 채운다.
        Clock::time_point legStartedAt{};
        Clock::time_point restUntil{};
        Clock::time_point restAgainAt{};
        std::unordered_map<int64_t, Clock::time_point> pickupSentTimes;
        // 줍기가 거절된 룻(가방이 참 등). 다시 노리면 룻이 사라질 때까지 사냥하지 않고 서 있는다.
        std::unordered_set<int64_t> refusedLoots;
    };

    // 한 틱의 입력과 결정. 결정은 "어디로 갈지·무엇을 할지"까지이고 걸음 크기·패킷은 봇이 정한다.
    struct Context
    {
        // 입력
        Clock::time_point now{};
        Common::Position self{};
        int32_t hp{};
        int32_t maxHp{};
        // 지금 존에서 내 HP 를 받았나. 입장 HP 는 입장 통지보다 늦게 와 그 사이 hp 는 옛 존 값이다: 받기 전엔 쉬기를 새로 정하지 않는다.
        bool isHpKnown{};
        std::span<const SeenUnit> units;
        std::span<const Common::Position> waypoints;
        // 사냥 대상에게 다가가는 거리(기본 공격 첫 단계가 닿는 곳). 이 안이면 attack 에 대상을 낸다(어느 기술을 쓸지는 PickSkill).
        float attackRange{};
        // 직업 기술 중 가장 먼 닿는 곳. attackRange 밖이어도 이 안이면 attack 에 대상을 낸다(그 거리에 닿는 퀵슬롯 기술은 PickSkill 이 고른다).
        float skillRange{};
        const BotBrainConfig* config{};
        Memory* memory{};

        // 결정
        Common::EBotState state{Common::EBotState::None};
        // 비면 선다
        std::optional<Common::Position> goal;
        // goal 에서 이만큼 떨어지면 멈춘다
        float stopAt{0.0f};
        // 때릴 수 있는 거리의 사냥 대상. 보낼지(시전·쿨다운)와 기술은 봇이 PickSkill 로 정한다.
        std::optional<Common::UnitId> attack;
        std::optional<Common::UnitId> pickup;
    };

    // 웨이포인트에 닿았다고 보는 거리.
    inline constexpr float kArriveDistance = 1.5f;
    // 같은 룻에 줍기를 다시 보내는 간격(결과가 늦게 와도 두드리지 않게).
    inline constexpr std::chrono::milliseconds kPickupResend{500};

    void Think(Context& context);

    // 직업 기술 하나의 봇 쪽 상태. BotAgent 가 로그인 때 직업 기술마다 만든다(자기 효과 기술은 넣지 않는다 -- BotAgent::SetUpSkills).
    // 전제: 기본 공격 단계(isBasic)가 앞에 연타 순서대로 온다(classes.csv basic_skills 다음 skills).
    struct SkillSlot
    {
        const Common::SkillSpec* spec{};
        // basic_skills(기본 공격 연타 단계)인가
        bool isBasic{};
        // 이 전에 보내면 서버가 Cooldown 으로 거절한다(보낸 시각 + 쿨다운 + 여유)
        Clock::time_point readyAt{};
        // 서버가 UnknownSkill 로 거절했다(봇과 Zone 의 데이터가 갈림). 다시 쓰지 않는다
        bool isRefused{};
    };

    // distance 거리의 대상에게 지금 쓸 기술의 slots 안 번호. 쓸 것이 없으면 nullopt. 고르는 규칙은 BotBrain.cpp.
    // basicsSinceQuick = 마지막 퀵슬롯 기술 뒤에 친 기본 공격 수(BotAgent 가 센다): 연타 다음 단계와 퀵슬롯 차례를 정한다.
    [[nodiscard]] std::optional<size_t> PickSkill(std::span<const SkillSlot> slots, float distance, int32_t mp,
                                                  bool isStanding, size_t basicsSinceQuick, Clock::time_point now);

    [[nodiscard]] float Distance(const Common::Position& a, const Common::Position& b) noexcept;
}
