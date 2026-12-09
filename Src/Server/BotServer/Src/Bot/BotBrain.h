#pragma once

#include "App/BotConfig.h"
#include "Server/Common/Gen/Bot.h"
#include "Server/Common/Gen/ClientZone.h"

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
        Clock::time_point attackReadyAt{};
        std::unordered_map<int64_t, Clock::time_point> pickupSentAt;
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
        bool hpKnown{};
        std::span<const SeenUnit> units;
        std::span<const Common::Position> waypoints;
        float attackRange{};
        std::chrono::milliseconds attackCooldown{};
        const BotBrainConfig* config{};
        Memory* memory{};

        // 결정
        Common::EBotState state{Common::EBotState::None};
        std::optional<Common::Position> goal;   // 비면 선다
        float stopAt{0.0f};                     // goal 에서 이만큼 떨어지면 멈춘다
        std::optional<Common::UnitId> attack;
        std::optional<Common::UnitId> pickup;
    };

    // 웨이포인트에 닿았다고 보는 거리.
    inline constexpr float kArriveDistance = 1.5f;
    // 같은 룻에 줍기를 다시 보내는 간격(결과가 늦게 와도 두드리지 않게).
    inline constexpr std::chrono::milliseconds kPickupResend{500};

    void Think(Context& context);

    [[nodiscard]] float Distance(const Common::Position& a, const Common::Position& b) noexcept;
}
