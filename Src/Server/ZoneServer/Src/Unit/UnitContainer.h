#pragma once

#include "Player/Player.h"
#include "Unit/Unit.h"

#include "Server/Core/Src/Sync/LockedQueue.h"

namespace Core
{
    class WorkerPool;
}

// 플레이어는 두 맵에 같이 든다: 전체를 도는 일(틱)과 사람만 도는 일(대상 목록·접속자 수)이 둘 다 잦다.
// 틱이 도는 동안 맵이 바뀐다(BASIC 입장·퇴장·줍기, TICK 스폰). 잠금으로 버티지 않고 지연 파괴로 푼다: TryRemoveUnit 은 대기줄에만
// 넣고 실제로 빠지는 것은 틱 끝(OnEndTick)이다. 그래서 _readiedUnits 는 잠금 없는 스냅샷이고 raw 포인터여도 안전하며
// (그 틱 동안 _removingUnits 가 붙든다), 맵이 아니라 스냅샷이라 병렬 틱이 된다.
// BROADCAST·LB 는 이 컨테이너를 보지 않는다(대상 목록 사본만 받는다).
class UnitContainer final
{
public:
    UnitContainer() = default;

    UnitContainer(const UnitContainer&) = delete;
    UnitContainer& operator=(const UnitContainer&) = delete;

    // ── 어느 레인이든(BASIC·TICK) ─────────────────────────────────────────────

    // 틱 목록은 다음 틱에 편입한다: 지금 순회 중일 수 있다.
    // 같은 unitId 가 이미 있으면 넣지 않고 Error 후 false: 덮어쓰면 먼저 든 유닛이 맵에서 빠진 채 틱 목록에만 남는다.
    [[nodiscard]] bool TryAddUnit(const Unit::SPtr& unit);

    // 틱이 끝날 때까지는 살아 있다.
    bool TryRemoveUnit(const Common::UnitId unitId);

    [[nodiscard]] Unit::SPtr FindUnit(const Common::UnitId unitId) const;
    [[nodiscard]] Player::SPtr FindPlayer(const Common::UnitId unitId) const;

    // func 안에서 Add/Remove 를 부르지 말 것: 같은 뮤텍스를 다시 잡는다.
    void ForEachPlayer(const std::function<void(const Player::SPtr&)>& func) const;

    [[nodiscard]] size_t GetPlayerCount() const;

    // 사본으로 넘긴다: BROADCAST 가 이 컨테이너를 다시 보면 그 레인이 이 잠금에 묶인다.
    [[nodiscard]] std::vector<ClientRoute> CollectClientRoutes() const;

    // ── TICK 레인 ─────────────────────────────────────────────────────────────

    // pool 이 없으면 이 스레드 혼자 돈다(테스트). 있으면 이 스레드도 같이 돌고 다 끝나야 돌아온다.
    void Tick(const UnitTickContext& context, Core::WorkerPool* pool);

    // 같은 틱에 들어왔다 나간 유닛은 어느 쪽에도 없다(아무도 본 적이 없다).
    struct TickChanges
    {
        std::vector<Unit::SPtr> enteredUnits;
        std::vector<Unit::SPtr> removedUnits;
    };

    // 전제: Tick 과 같은 레인에서 순회가 끝난 뒤. 돌려준 shared_ptr 이 파괴 대상을 붙들어 받은 쪽이 다 쓴 뒤 소멸한다.
    [[nodiscard]] TickChanges OnEndTick();

    // OnEndTick 이 바뀐 만큼만 고친다: 지표가 전 유닛을 훑으면 그 틱만 길어져 계측이 TickP99·Max 를 올린다. TICK 레인에서만.
    [[nodiscard]] uint32_t GetReadiedCount(const Unit::EType type) const noexcept
    {
        return _readiedCounts[static_cast<size_t>(type)];
    }

    // 병렬 아님. 전제: TICK 레인에서 OnEndTick 뒤에만.
    template <typename TFunc>
    void ForEachReadied(TFunc&& func) const
    {
        for (Unit* const unit : _readiedUnits)
        {
            func(*unit);
        }
    }

private:
    mutable std::shared_mutex _unitsMutex;
    std::unordered_map<Common::UnitId, Unit::SPtr> _units;

    // _units 와 같은 키, 같은 객체.
    mutable std::shared_mutex _playersMutex;
    std::unordered_map<Common::UnitId, Unit::SPtr> _players;

    // shared_ptr 로 붙드는 것이 지연 파괴의 핵심이다: 없으면 _readiedUnits 의 raw 포인터가 매달린다.
    Core::LockedQueue<Unit::SPtr> _removingUnits;
    Core::LockedQueue<Unit::SPtr> _readyingUnits;

    // TICK 전용이라 잠금이 없다. 소유권은 _units 와 위 두 대기줄에 있다.
    std::vector<Unit*> _readiedUnits;
    std::array<uint32_t, static_cast<size_t>(Unit::EType::Ghost) + 1> _readiedCounts{};
};
