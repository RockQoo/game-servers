#pragma once

#include "Monster/MonsterAiComponent.h"

#include "Server/Common/Src/Combat.h"
#include "Server/Common/Src/CurrencyType.h"
#include "Server/Common/Src/Ids.h"
#include "Server/Common/Src/Packet/ZonePackets.h"

class Zone;

// 존 하나의 바닥 룻. 몬스터가 죽으면 그 자리에 **골드 하나**와 가끔 **아이템 하나**를 떨어뜨리고,
// 아무도 줍지 않으면 lifetime 뒤에 치운다.
//
//   몬스터 사망(CombatResolver::Resolve) -> Drop -> AddUnit(Loot)   -> 다음 틱에 시야 출현
//   줍기(그 사람 BASIC, PlayerLoot)       -> IsTaken 확인 + MarkTaken + RemoveUnit -> 틱 끝에 시야 사라짐
//   시간 초과(이 클래스 Tick)             -> TryMarkTaken + RemoveUnit
//
// 줍기와 시간 초과가 겹쳐도 룻 칸의 잠금 안에서 먼저 표시한 쪽만 이긴다(LootComponent).
//
// **TICK 레인 전용**(Drop 은 전투 2단계, Tick 은 존 틱이 부른다 -- 둘 다 존 틱의 한 스레드). 목록은 잠금이 없다.
class LootSpawner final
{
public:
    using Clock = std::chrono::steady_clock;

    struct Config
    {
        std::chrono::milliseconds lifetime{30'000};
        double itemChance{0.3};       // 아이템이 같이 떨어질 확률
        uint32_t seed{std::random_device{}()};
    };

    explicit LootSpawner(Zone& zone, const Config& config = {})
        : _zone(zone)
        , _config(config)
        , _random(config.seed)
    {
    }

    LootSpawner(const LootSpawner&) = delete;
    LootSpawner& operator=(const LootSpawner&) = delete;

    // 그 몬스터 종류의 룻(monsters.csv 의 gold·drop_item)을 그 자리에 떨어뜨린다. 골드는 늘, 아이템은 확률로.
    // 떨어뜨린 룻 유닛 id 를 돌려준다(처치자 즉시 지급이 이 id 로 줍는다 -- Zone::OfferKillLoot).
    std::vector<Common::UnitId> Drop(const MonsterSpec& spec, const Common::Position position, const Clock::time_point now);

    // 시간이 지난 룻을 치우고, 주워져 이미 빠진 것을 목록에서 지운다.
    void Tick(const Clock::time_point now);

    // 테스트·통계용. 지금 바닥에 있는 수, 떨어뜨린 수, 시간이 지나 치운 수.
    [[nodiscard]] size_t GetActiveCount() const noexcept { return _active.size(); }
    [[nodiscard]] uint64_t GetDroppedTotal() const noexcept { return _droppedTotal; }
    [[nodiscard]] uint64_t GetExpiredTotal() const noexcept { return _expiredTotal; }

private:
    struct Active
    {
        Common::UnitId unitId{};
        Clock::time_point expireAt{};
    };

    [[nodiscard]] Common::UnitId Spawn(const Common::Position position, const EItemType itemType, const int32_t amount,
                                       const Clock::time_point now);

    Zone& _zone;
    const Config _config;
    std::mt19937 _random;
    std::vector<Active> _active;
    uint64_t _droppedTotal{};
    uint64_t _expiredTotal{};
};
