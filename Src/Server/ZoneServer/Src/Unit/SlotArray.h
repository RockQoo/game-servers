#pragma once

// 타입마다 칸 번호(TSlotEnum, 끝에 Count)가 하나인 고정 칸 배열. 칸 번호가 곧 배열 인덱스라 검색 없이 찾는다(Unit 컴포넌트, Player 모델).
// 전제: 칸은 만들 때만 채운다 -- 그 뒤 바뀌지 않아 잠그지 않고 읽는다.
// 함정: Find 는 칸 번호만 보고 static_cast 한다. 두 타입이 같은 칸이면 다른 타입으로 읽으므로 타입 목록을 IsEachSlotCoveredOnce 로 static_assert 한다.
template <typename TSlotEnum, typename TSlotBase>
class SlotArray final
{
public:
    static constexpr size_t kCount = std::to_underlying(TSlotEnum::Count);

    // 이미 찬 칸이면 채우지 않고 false.
    template <typename TSlot, typename... Args>
    [[nodiscard]] bool TryEmplace(const TSlotEnum slot, Args&&... args)
    {
        auto& entry = _slots.at(std::to_underlying(slot));
        if (entry != nullptr)
        {
            return false;
        }
        entry = std::make_unique<TSlot>(std::forward<Args>(args)...);
        return true;
    }

    // 빈 칸이면 nullptr. TSlot 에 const 를 붙이면 const 로 받는다.
    template <typename TSlot>
    [[nodiscard]] TSlot* Find(const TSlotEnum slot) const noexcept
    {
        return static_cast<TSlot*>(_slots.at(std::to_underlying(slot)).get());
    }

    [[nodiscard]] auto begin() const noexcept { return _slots.begin(); }
    [[nodiscard]] auto end() const noexcept { return _slots.end(); }

private:
    std::array<typename TSlotBase::UPtr, kCount> _slots{};
};

// 타입 목록이 칸을 빠짐없이 한 번씩만 덮으면 true.
template <typename TSlotEnum, typename... Ts>
consteval bool IsEachSlotCoveredOnce()
{
    std::array<bool, std::to_underlying(TSlotEnum::Count)> usedSlots{};
    for (const TSlotEnum slot : {static_cast<TSlotEnum>(Ts::kSlot)...})
    {
        auto& seen = usedSlots.at(std::to_underlying(slot));
        if (seen)
        {
            return false;
        }
        seen = true;
    }
    return sizeof...(Ts) == usedSlots.size();
}
