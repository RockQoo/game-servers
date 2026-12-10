#include "pch.h"
#include "Unit/UnitContainer.h"

#include "Player/Player.h"

#include "Server/Core/Src/Thread/WorkerPool.h"

bool UnitContainer::AddUnit(const Unit::SPtr& unit)
{
    if (unit == nullptr)
    {
        return false;
    }

    const auto unitId = unit->GetUnitId();

    {
        std::unique_lock lock(_unitsMutex);
        if (!_units.try_emplace(unitId, unit).second)
        {
            lock.unlock();
            LOG.Error(ELogCategory::Zone, "같은 unitId 가 이미 있어 넣지 않는다").KV("UnitId", unitId);
            return false;
        }
    }

    if (unit->IsPlayer())
    {
        std::unique_lock lock(_playersMutex);
        _players.insert_or_assign(unitId, unit);
    }

    {
        std::scoped_lock lock(_readyingMutex);
        _readyingUnits.push_back(unit);
    }
    return true;
}

bool UnitContainer::RemoveUnit(const Common::UnitId unitId)
{
    Unit::SPtr removed;

    {
        std::unique_lock lock(_unitsMutex);
        const auto found = _units.find(unitId);
        if (found == _units.end())
        {
            return false;
        }

        removed = std::move(_units.extract(found).mapped());
    }

    if (removed->IsPlayer())
    {
        std::unique_lock lock(_playersMutex);
        _players.erase(unitId);
    }

    // 여기서 지우지 않는다: 순회 중인 틱 스냅샷에 들어 있을 수 있다. OnEndTick 이 확정한다.
    {
        std::scoped_lock lock(_removingMutex);
        _removingUnits.push_back(std::move(removed));
    }

    return true;
}

Unit::SPtr UnitContainer::FindUnit(const Common::UnitId unitId) const
{
    std::shared_lock lock(_unitsMutex);
    const auto found = _units.find(unitId);
    return found == _units.end() ? nullptr : found->second;
}

std::shared_ptr<Player> UnitContainer::FindPlayer(const Common::UnitId unitId) const
{
    std::shared_lock lock(_playersMutex);
    const auto found = _players.find(unitId);
    if (found == _players.end())
    {
        return nullptr;
    }

    // _players 에 들어가는 조건이 IsPlayer() 하나라 static 캐스트가 안전하다.
    return std::static_pointer_cast<Player>(found->second);
}

void UnitContainer::ForEachPlayer(const std::function<void(const std::shared_ptr<Player>&)>& func) const
{
    std::shared_lock lock(_playersMutex);
    for (const auto& [unitId, unit] : _players)
    {
        func(std::static_pointer_cast<Player>(unit));
    }
}

size_t UnitContainer::GetPlayerCount() const
{
    std::shared_lock lock(_playersMutex);
    return _players.size();
}

std::vector<ClientRoute> UnitContainer::CollectClientRoutes() const
{
    std::vector<ClientRoute> routes;

    std::shared_lock lock(_playersMutex);
    routes.reserve(_players.size());
    for (const auto& [unitId, unit] : _players)
    {
        routes.push_back(unit->GetClientRoute());
    }

    return routes;
}

void UnitContainer::Tick(const UnitTickContext& context, Core::WorkerPool* const pool)
{
    auto tickOne = [&context](Unit* unit) noexcept
    {
        // 워커 스레드에서 예외가 새면 std::terminate 다: 유닛 하나 때문에 프로세스가 죽지 않게.
        try
        {
            unit->Tick(context);
        }
        catch (const std::exception& ex)
        {
            LOG.Error(ELogCategory::Zone, "유닛 틱 중 예외")
                .KV("UnitId", unit->GetUnitId()).KV("What", ex.what());
        }
        catch (...)
        {
            LOG.Error(ELogCategory::Zone, "유닛 틱 중 알 수 없는 예외")
                .KV("UnitId", unit->GetUnitId());
        }
    };

    if (pool == nullptr)
    {
        std::ranges::for_each(_readiedUnits, tickOne);
        return;
    }
    pool->ForEach(std::span<Unit*>(_readiedUnits), tickOne);
}

UnitContainer::TickChanges UnitContainer::OnEndTick()
{
    // 편입을 파괴보다 먼저 확정한다: 같은 틱에 들어왔다 나간 유닛은 양쪽에 있어, 파괴를 먼저 하면 지울 것이 없고 뒤이은
    // 편입이 raw 포인터를 넣은 채 마지막 shared_ptr 이 풀린다(다음 틱이 해제된 메모리를 돈다).
    // removing 을 readying 보다 먼저 가져온다: 반대면 그 사이 Add·Remove 가 끼어 removing 만 이번 틱에 풀린다. 이 순서면
    // removing 의 유닛은 스냅샷이나 readying 에 있다(플레이어는 Add·Remove 가 같은 BASIC 레인, 몬스터·룻은 TICK 이 넣는다).
    std::vector<Unit::SPtr> removing;
    {
        std::scoped_lock lock(_removingMutex);
        removing.swap(_removingUnits);
    }

    std::vector<Unit::SPtr> readying;
    {
        std::scoped_lock lock(_readyingMutex);
        readying.swap(_readyingUnits);
    }

    // ── 편입 확정 ──
    _readiedUnits.reserve(_readiedUnits.size() + readying.size());
    for (const auto& unit : readying)
    {
        _readiedUnits.push_back(unit.get());
        ++_readiedCounts[static_cast<size_t>(unit->GetType())];
    }

    // ── 파괴 확정 ──
    // 다시 들어온 같은 사람은 새 객체라 removingSet 에 걸리지 않는다.
    if (removing.empty())
    {
        return TickChanges{std::move(readying), {}};
    }

    const auto removingSet = removing
        | std::views::transform([](const auto& unit) { return static_cast<const Unit*>(unit.get()); })
        | std::ranges::to<std::unordered_set>();
    std::erase_if(_readiedUnits, [this, &removingSet](const Unit* unit)
    {
        if (!removingSet.contains(unit))
        {
            return false;
        }
        --_readiedCounts[static_cast<size_t>(unit->GetType())];   // 같은 틱에 들어왔다 나간 것도 위 편입에서 셌다
        return true;
    });

    // 같은 틱에 들어왔다 나간 유닛은 편입 목록에서도 뺀다: 격자에 넣었다 바로 빼면 아무도 본 적 없는 유닛의 출현·사라짐이 나간다.
    std::erase_if(readying, [&removingSet](const auto& unit) { return removingSet.contains(unit.get()); });

    return TickChanges{std::move(readying), std::move(removing)};
}
