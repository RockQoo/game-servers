#pragma once

#include "Server/Core/Src/Sync/RwLocked.h"

class Unit;
struct UnitTickContext;

// 유닛 컴포넌트가 들어가는 칸. **칸 번호가 곧 배열 인덱스다** -- 컴포넌트마다 자기 칸(kSlot)을 알고 있어서
// 꺼낼 때 검색 없이 바로 찾는다. 컴포넌트를 늘리면 여기에 한 줄, 그 클래스에 kSlot 한 줄이다.
//
// 유닛 종류마다 채우는 칸이 다르다. 비어 있는 칸은 틱도 돌지 않는다.
enum class EUnitComponent : uint8_t
{
    Move,
    Combat,
    MonsterAi,   // 몬스터만
    Loot,        // 룻만(무엇이 얼마나, 누가 주웠나)
    Count,
};

inline constexpr size_t kUnitComponentCount = std::to_underlying(EUnitComponent::Count);

// 컴포넌트가 틱을 어떻게 받는가. **잠금을 누가 잡는지가 다르다.**
//
//   None   틱이 없다. 칸을 돌 때 잠그지도 않는다
//   Read   틀이 읽기 잠금을 잡고 `OnTick(owner, context) const` 를 부른다 -- 다른 스레드의 읽기와 같이 돈다
//   Write  틀이 쓰기 잠금을 잡고 `OnTick(owner, context)` 를 부른다
//   Self   틀은 잠그지 않고 `static Tick(RwLocked<T>&, owner, context)` 를 부른다. 컴포넌트가 스스로 잠근다 --
//          "읽기로 먼저 걸러서 할 일이 있을 때만 쓰기"처럼 잠금을 나눠 잡아야 할 때
enum class ETickMode : uint8_t
{
    None,
    Read,
    Write,
    Self,
};

// 컴포넌트가 갖춰야 할 것: 자기 칸과 틱 방식.
template <typename T>
concept UnitComponentType = requires {
    { T::kSlot } -> std::convertible_to<EUnitComponent>;
    { T::kTickMode } -> std::convertible_to<ETickMode>;
};

// 칸 하나. 종류가 다른 `RwLocked<T>` 를 한 배열에 담으려고 틱만 가상 함수로 둔다.
class IUnitComponentSlot
{
public:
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
