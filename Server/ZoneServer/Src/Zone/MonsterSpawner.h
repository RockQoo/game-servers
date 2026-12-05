#pragma once

#include "Monster/MonsterAiComponent.h"

#include "Server/Common/Src/Combat.h"
#include "Server/Common/Src/Ids.h"
#include "Server/Common/Src/Packet/ZonePackets.h"

class Zone;

// 존 하나의 몬스터 자리들. 자리마다 종류와 처음 위치가 정해져 있고, 그 자리의 몬스터가 죽으면
//
//   죽음 -> 시체로 corpse 만큼 남음 -> 컨테이너에서 뺌(RemoveUnit) -> respawn 만큼 뒤 **새 unitId 로 새 몬스터**(AddUnit)
//
// 를 되풀이한다. 같은 객체를 되살리지 않는다 -- 생성·삭제가 실제로 계속 일어나야 컨테이너의 지연 파괴, 시야 출현·사라짐,
// 판정과 적용 사이에 사라진 대상 같은 경로가 늘 돈다.
//
// **TICK 레인 전용**(존 틱이 부른다). 자리 목록은 이 레인만 만지므로 잠금이 없다. 컨테이너는 원래 여러 레인이 같이 쓴다.
class MonsterSpawner final
{
public:
    using Clock = std::chrono::steady_clock;

    struct Timing
    {
        std::chrono::milliseconds corpse{3000};
        std::chrono::milliseconds respawn{5000};
    };

    explicit MonsterSpawner(Zone& zone, const Timing timing = {}) noexcept
        : _zone(zone)
        , _timing(timing)
    {
    }

    MonsterSpawner(const MonsterSpawner&) = delete;
    MonsterSpawner& operator=(const MonsterSpawner&) = delete;

    // 자리를 하나 만들고 바로 세운다. 존이 뜰 때(레인 시작 전) 부른다. spec 은 GameData(전역)의 몬스터 행이라 존보다 오래 산다.
    // respawn 이 있으면 이 자리만 Timing::respawn 대신 그 값을 쓴다(spawns.csv respawn_ms -- 몰이 스폰).
    void AddSlot(const MonsterSpec& spec, const Common::Position home,
                 const std::optional<std::chrono::milliseconds> respawn = std::nullopt);

    // 시체 치우기와 다시 세우기. **TICK 레인에서, 유닛 틱과 전투 적용이 끝난 뒤.**
    void Tick(const Clock::time_point now);

    [[nodiscard]] size_t GetSlotCount() const noexcept { return _slots.size(); }
    [[nodiscard]] uint64_t GetSpawnedTotal() const noexcept { return _spawnedTotal; }
    [[nodiscard]] uint64_t GetDespawnedTotal() const noexcept { return _despawnedTotal; }

    // 그 자리에 지금 서 있는 몬스터(없으면 무효 id). 테스트가 본다.
    [[nodiscard]] Common::UnitId GetSlotUnit(const size_t index) const { return _slots.at(index).unitId; }

private:
    struct Slot
    {
        const MonsterSpec* spec{};
        Common::Position home{};
        Common::UnitId unitId{};          // 무효면 비어 있다
        Clock::time_point respawnAt{};    // 비어 있을 때 다시 세울 시각
        std::optional<std::chrono::milliseconds> respawn;   // 이 자리만의 다시 서기(없으면 Timing::respawn)
    };

    void Spawn(Slot& slot);

    Zone& _zone;
    const Timing _timing;
    std::vector<Slot> _slots;
    uint64_t _spawnedTotal{};
    uint64_t _despawnedTotal{};
};
