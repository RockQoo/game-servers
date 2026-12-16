#pragma once

#include "Monster/MonsterAiComponent.h"

#include "Server/Common/Src/Combat.h"
#include "Server/Common/Src/Ids.h"
#include "Server/Common/Src/Packet/ZonePackets.h"

class Zone;

// 죽음 -> 시체(corpse) -> TryRemoveUnit -> respawn 뒤 새 unitId 로 TryAddUnit. 같은 객체를 되살리지 않는다: 생성·삭제가 계속
// 일어나야 지연 파괴, 시야 출현·사라짐, 판정과 적용 사이에 사라진 대상 같은 경로가 늘 돈다.
// 틱마다 자리를 훑지 않는다: 죽음 통지(OnKilled)로 시체 치울 시각을, 치울 때 다시 세울 시각을 대기열에 넣고 때가 된 것만 본다.
// 전제: 이 스포너가 세운 몬스터는 죽을 때 OnKilled 가 불리고(CombatResolver::OnKilled), 스포너 말고는 컨테이너에서 빼지 않는다.
// TICK 레인 전용이라 자리 목록은 잠금이 없다(컨테이너는 원래 여러 레인이 같이 쓴다).
class MonsterSpawner final
{
public:
    using Clock = std::chrono::steady_clock;

    struct Timing
    {
        static constexpr std::chrono::milliseconds kDefaultCorpse{3000};
        static constexpr std::chrono::milliseconds kDefaultRespawn{5000};

        std::chrono::milliseconds corpse{kDefaultCorpse};
        std::chrono::milliseconds respawn{kDefaultRespawn};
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

    // 전투 적용(같은 TICK 스레드)이 몬스터가 쓰러진 그 자리에서 부른다. 이 스포너가 세운 몬스터가 아니면 아무것도 하지 않는다.
    void OnKilled(const Common::UnitId unitId, const Clock::time_point diedAt);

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
        // 무효면 비어 있다
        Common::UnitId unitId{};
        // 비어 있을 때 다시 세울 시각
        Clock::time_point respawnAt{};
        // 없으면 Timing::respawn
        std::optional<std::chrono::milliseconds> respawn;
        // 없으면 Timing::corpse
        std::optional<std::chrono::milliseconds> corpse;
    };

    // 자리 하나에 대기열 항목은 많아야 하나다(살아 있으면 0, 시체면 치울 시각, 비었으면 세울 시각).
    struct Due
    {
        Clock::time_point at;
        size_t slot{};
    };

    void Spawn(const size_t index);
    void PushDue(const Clock::time_point at, const size_t slot);

    Zone& _zone;
    const Timing _timing;
    std::vector<Slot> _slots;
    // 살아 있는 몬스터 -> 자리
    std::unordered_map<Common::UnitId, size_t> _unitSlots;
    // 시각이 가장 이른 것이 앞인 힙
    std::vector<Due> _dueEntries;
    // Tick 이 쓰는 버퍼(틱마다 할당하지 않게)
    std::vector<size_t> _dueSlots;
    uint64_t _spawnedTotal{};
    uint64_t _despawnedTotal{};
};
