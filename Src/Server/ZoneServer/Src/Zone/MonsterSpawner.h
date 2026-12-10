#pragma once

#include "Monster/MonsterAiComponent.h"

#include "Server/Common/Src/Combat.h"
#include "Server/Common/Src/Ids.h"
#include "Server/Common/Src/Packet/ZonePackets.h"

class Zone;

// 죽음 -> 시체(corpse) -> RemoveUnit -> respawn 뒤 새 unitId 로 AddUnit. 같은 객체를 되살리지 않는다: 생성·삭제가 계속
// 일어나야 지연 파괴, 시야 출현·사라짐, 판정과 적용 사이에 사라진 대상 같은 경로가 늘 돈다.
// TICK 레인 전용이라 자리 목록은 잠금이 없다(컨테이너는 원래 여러 레인이 같이 쓴다).
class MonsterSpawner final
{
public:
    using Clock = std::chrono::steady_clock;

    struct Timing
    {
        std::chrono::milliseconds corpse{3000};
        std::chrono::milliseconds respawn{5000};
    };

    // 기본 인자 {} 대신 위임: clang 은 둘레 클래스 안에서 기본 멤버 초기화가 있는 중첩 struct 를 기본 인자로 못 쓴다(CWG 1397).
    explicit MonsterSpawner(Zone& zone) noexcept
        : MonsterSpawner(zone, Timing{})
    {
    }

    MonsterSpawner(Zone& zone, const Timing timing) noexcept
        : _zone(zone)
        , _timing(timing)
    {
    }

    MonsterSpawner(const MonsterSpawner&) = delete;
    MonsterSpawner& operator=(const MonsterSpawner&) = delete;

    // 존이 뜰 때(레인 시작 전) 부른다. spec 은 전역 GameData 행이라 존보다 오래 산다.
    // 있는 값만 이 자리에서 Timing 대신 쓴다(spawns.csv respawn_ms·corpse_ms).
    void AddSlot(const MonsterSpec& spec, const Common::Position home,
                 const std::optional<std::chrono::milliseconds> respawn = std::nullopt,
                 const std::optional<std::chrono::milliseconds> corpse = std::nullopt);

    // TICK 레인에서, 유닛 틱과 전투 적용이 끝난 뒤.
    void Tick(const Clock::time_point now);

    [[nodiscard]] size_t GetSlotCount() const noexcept { return _slots.size(); }
    [[nodiscard]] uint64_t GetSpawnedTotal() const noexcept { return _spawnedTotal; }
    [[nodiscard]] uint64_t GetDespawnedTotal() const noexcept { return _despawnedTotal; }

    // 없으면 무효 id. 테스트가 본다.
    [[nodiscard]] Common::UnitId GetSlotUnit(const size_t index) const { return _slots.at(index).unitId; }

private:
    struct Slot
    {
        const MonsterSpec* spec{};
        Common::Position home{};
        Common::UnitId unitId{};          // 무효면 비어 있다
        Clock::time_point respawnAt{};    // 비어 있을 때 다시 세울 시각
        std::optional<std::chrono::milliseconds> respawn;   // 없으면 Timing::respawn
        std::optional<std::chrono::milliseconds> corpse;    // 없으면 Timing::corpse
    };

    void Spawn(Slot& slot);

    Zone& _zone;
    const Timing _timing;
    std::vector<Slot> _slots;
    uint64_t _spawnedTotal{};
    uint64_t _despawnedTotal{};
};
