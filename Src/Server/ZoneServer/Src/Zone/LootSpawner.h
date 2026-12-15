#pragma once

#include "Monster/MonsterAiComponent.h"

#include "Server/Common/Src/Combat.h"
#include "Server/Common/Gen/Item.h"
#include "Server/Common/Src/Ids.h"
#include "Server/Common/Src/Packet/ZonePackets.h"

class Zone;

// 줍기(PlayerLoot, 그 사람 BASIC)와 시간 초과(Tick)가 겹쳐도 룻 칸 잠금 안에서 먼저 표시한 쪽만 이긴다(LootComponent).
// TICK 레인 전용(Drop 은 전투 2단계, Tick 은 존 틱 -- 같은 스레드)이라 목록은 잠금이 없다.
class LootSpawner final
{
public:
    using Clock = std::chrono::steady_clock;

    struct Config
    {
        static constexpr std::chrono::milliseconds kDefaultLifetime{30'000};

        std::chrono::milliseconds lifetime{kDefaultLifetime};
        uint32_t seed{std::random_device{}()};
    };

    // 기본 인자 {} 대신 위임: clang 은 둘레 클래스 안에서 기본 멤버 초기화가 있는 중첩 struct 를 기본 인자로 못 쓴다(CWG 1397).
    explicit LootSpawner(Zone& zone)
        : LootSpawner(zone, Config{})
    {
    }

    LootSpawner(Zone& zone, const Config& config)
        : _zone(zone)
        , _config(config)
        , _random(config.seed)
    {
    }

    LootSpawner(const LootSpawner&) = delete;
    LootSpawner& operator=(const LootSpawner&) = delete;

    // 골드는 늘, 아이템은 spec.dropChance 확률로(dropPick Random 이면 종류도 무작위). 돌려준 id 로 처치자 즉시 지급이 줍는다(Zone::OfferKillLoot).
    std::vector<Common::UnitId> Drop(const MonsterSpec& spec, const Common::Position position,
                                     const Clock::time_point now);

    void Tick(const Clock::time_point now);

    // 테스트·통계용. 만기 전에 주워 간 룻도 만기 시각까지 센다(Tick 이 만기가 지난 것만 보므로).
    [[nodiscard]] size_t GetActiveCount() const noexcept { return _activeLoots.size(); }
    [[nodiscard]] uint64_t GetDroppedTotal() const noexcept { return _droppedTotal; }
    [[nodiscard]] uint64_t GetExpiredTotal() const noexcept { return _expiredTotal; }

private:
    struct Active
    {
        Common::UnitId unitId{};
        Clock::time_point expireAt{};
    };

    // drop_pick random 의 풀: items.csv 의 재료(material) 전부.
    [[nodiscard]] const std::vector<Common::ItemTemplateId>& RandomPool();

    [[nodiscard]] Common::UnitId Spawn(const Common::Position position, const Common::ItemTemplateId templateId,
                                       const int32_t amount, const Clock::time_point now);

    Zone& _zone;
    const Config _config;
    std::mt19937 _random;
    // 만기 시각 순(같으면 넣은 순)
    std::vector<Active> _activeLoots;
    std::optional<std::vector<Common::ItemTemplateId>> _randomPool;
    uint64_t _droppedTotal{};
    uint64_t _expiredTotal{};
};
