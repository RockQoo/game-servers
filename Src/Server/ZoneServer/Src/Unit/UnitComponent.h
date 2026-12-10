#pragma once

#include "Server/Core/Src/Sync/RwLocked.h"

class Unit;
struct UnitTickContext;

// 칸 번호가 곧 배열 인덱스라 검색 없이 찾는다. 컴포넌트를 늘리면 여기에 한 줄, 그 클래스에 kSlot 한 줄.
enum class EUnitComponent : uint8_t
{
    Move,
    Combat,
    MonsterAi,   // 몬스터만
    Loot,        // 룻만
    Count,
};

inline constexpr size_t kUnitComponentCount = std::to_underlying(EUnitComponent::Count);

// 틱 때 잠금을 누가 잡는가. Self 는 컴포넌트가 스스로 잠근다 -- 읽기로 먼저 걸러 할 일이 있을 때만 쓰기처럼 나눠 잡을 때.
enum class ETickMode : uint8_t
{
    None,
    Read,
    Write,
    Self,
};

template <typename T>
concept UnitComponentType = requires {
    { T::kSlot } -> std::convertible_to<EUnitComponent>;
    { T::kTickMode } -> std::convertible_to<ETickMode>;
};

// 종류가 다른 RwLocked<T> 를 한 배열에 담으려고 틱만 가상 함수로 둔다.
class IUnitComponentSlot
{
public:
    using UPtr = std::unique_ptr<IUnitComponentSlot>;

    virtual ~IUnitComponentSlot() = default;

    [[nodiscard]] virtual ETickMode GetTickMode() const noexcept = 0;
    virtual void Tick(Unit& owner, const UnitTickContext& context) = 0;
};

template <UnitComponentType T>
class UnitComponentSlot final : public IUnitComponentSlot
{
public:
    template <typename... Args>
    explicit UnitComponentSlot(Args&&... args)
        : _component(std::forward<Args>(args)...)
    {
    }

    [[nodiscard]] Core::RwLocked<T>& Get() noexcept { return _component; }
    [[nodiscard]] const Core::RwLocked<T>& Get() const noexcept { return _component; }

    [[nodiscard]] ETickMode GetTickMode() const noexcept override { return T::kTickMode; }

    void Tick(Unit& owner, const UnitTickContext& context) override
    {
        if constexpr (T::kTickMode == ETickMode::Read)
        {
            _component->OnTick(owner, context);
        }
        else if constexpr (T::kTickMode == ETickMode::Write)
        {
            _component.WLock()->OnTick(owner, context);
        }
        else if constexpr (T::kTickMode == ETickMode::Self)
        {
            T::Tick(_component, owner, context);
        }
    }

private:
    Core::RwLocked<T> _component;
};
