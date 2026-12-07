#include "pch.h"
#include "Unit/UnitContainer.h"

#include "Player/Player.h"

void UnitContainer::AddUnit(const Unit::SPtr& unit)
{
    if (unit == nullptr)
    {
        return;
    }

    const auto unitId = unit->GetUnitId();

    {
        std::unique_lock lock(_unitsMutex);
        _units.insert_or_assign(unitId, unit);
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

    // **여기서 지우지 않는다.** 지금 이 유닛은 틱 스냅샷에 들어 있을 수 있고, 그 순회가
    // 끝나기 전에 죽으면 매달린 포인터가 된다. OnEndTick 이 확정한다.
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

    // _players 에 들어가는 조건이 IsPlayer() 하나라, 여기 있으면 Player 인 것이 보장된다.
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

std::vector<Core::SessionId> UnitContainer::CollectClientSessionIds() const
{
    std::vector<Core::SessionId> sessionIds;

    std::shared_lock lock(_playersMutex);
    sessionIds.reserve(_players.size());
    for (const auto& [unitId, unit] : _players)
    {
        sessionIds.push_back(unit->GetClientSessionId());
    }

    return sessionIds;
}

void UnitContainer::Tick(const UnitTickContext& context)
{
    // **맵이 아니라 스냅샷을 돈다.** BASIC 이 이번 틱 도중에 _units 를 바꿔도 이 벡터는
    // 흔들리지 않고, 그래서 락 없이 나눠 돌 수 있다.
    std::for_each(std::execution::par, _readiedUnits.begin(), _readiedUnits.end(),
                  [&context](Unit* unit)
                  {
                      // 여기서 예외가 새면 std::terminate 다 -- 유닛 하나 때문에 프로세스가
                      // 죽지 않도록 개별로 막는다.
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
                  });
}

UnitContainer::TickChanges UnitContainer::OnEndTick()
{
    // **removing 을 먼저 가져오고, 편입을 파괴보다 먼저 확정한다.**
    //
    // 같은 틱 사이에 들어왔다가 바로 나간 유닛은 readying 과 removing 양쪽에 있다. 파괴를
    // 먼저 하면 그 유닛은 아직 스냅샷에 없어 지울 것이 없고, 뒤이은 편입이 raw 포인터를
    // 넣은 채 마지막 shared_ptr 이 풀려 다음 틱이 해제된 메모리를 돈다.
    //
    // 가져오는 순서는 removing → readying 이다. Remove 는 늘 그 유닛의 Add 뒤에 오므로(같은
    // BASIC 레인), removing 에 잡힌 유닛은 이미 스냅샷에 있거나 바로 뒤에 가져오는 readying
    // 에 반드시 있다. 반대로 가져오면 그 사이에 Add 와 Remove 가 끼어 removing 만 이번 틱에
    // 풀리고 readying 은 다음 틱으로 넘어가 같은 문제가 생긴다.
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
    // 여기서 비로소 스냅샷에 들어간다. 이 함수가 끝나면 다음 틱부터 돈다.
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
        --_readiedCounts[static_cast<size_t>(unit->GetType())];   // 스냅샷에서 실제로 빠지는 것만(같은 틱에 들어왔다 나간 것은 위에서 셌다)
        return true;
    });

    // 같은 틱에 들어왔다 나간 유닛은 편입 목록에서도 뺀다 -- 격자에 넣었다 바로 빼면 아무도 본 적 없는
    // 유닛의 출현·사라짐이 나간다.
    std::erase_if(readying, [&removingSet](const auto& unit) { return removingSet.contains(unit.get()); });

    // 돌려준 shared_ptr 이 풀릴 때(부른 쪽이 시야를 다 고친 뒤) 파괴 대상이 실제로 소멸한다 --
    // **틱이 끝난 뒤**라는 점은 그대로다.
    return TickChanges{std::move(readying), std::move(removing)};
}
