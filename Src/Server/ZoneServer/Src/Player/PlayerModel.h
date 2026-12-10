#pragma once

#include "Server/Core/Src/Sync/RwLocked.h"

// 칸 번호가 곧 배열 인덱스다(Unit 의 EUnitComponent 와 같은 모양). 모델을 늘리면 여기에 한 줄, 그 모델에 kSlot 한 줄이다.
enum class EPlayerModel : uint8_t
{
    Mail,
    Currency,
    Bag,
    Level,
    Count,
};

inline constexpr size_t kPlayerModelCount = std::to_underlying(EPlayerModel::Count);

template <typename T>
concept PlayerModelType = requires {
    { T::kSlot } -> std::convertible_to<EPlayerModel>;
};

// Player::SlotOf 가 칸 번호만 보고 static_cast 하므로 두 모델이 같은 칸이면 다른 타입으로 읽는다. concept 로는 못 막아
// 모델 목록을 이것으로 static_assert 한다(PlayerContents.cpp).
template <PlayerModelType... Ts>
consteval bool CoversEachPlayerModelSlotOnce()
{
    std::array<bool, kPlayerModelCount> used{};
    for (const EPlayerModel slot : {static_cast<EPlayerModel>(Ts::kSlot)...})
    {
        auto& seen = used.at(std::to_underlying(slot));
        if (seen)
        {
            return false;
        }
        seen = true;
    }
    return sizeof...(Ts) == kPlayerModelCount;
}

// kLocked = true 인 모델만 RwLocked 로 담는다(이름이 있는지가 아니라 값을 본다). 아니면 그 사람 BASIC 레인 전용이다.
// 다른 레인에서 만지게 되면 kLocked = true 를 적는다: Player::Get 의 반환 타입이 바뀌어 호출부가 컴파일 오류로 드러난다.
template <PlayerModelType T>
using PlayerModelStorage = std::conditional_t<requires { requires static_cast<bool>(T::kLocked); }, Core::RwLocked<T>, T>;

class IPlayerModelSlot
{
public:
    using UPtr = std::unique_ptr<IPlayerModelSlot>;

    virtual ~IPlayerModelSlot() = default;
};

template <PlayerModelType T>
class PlayerModelSlot final : public IPlayerModelSlot
{
public:
    template <typename... Args>
    explicit PlayerModelSlot(Args&&... args)
        : _model(std::forward<Args>(args)...)
    {
    }

    [[nodiscard]] PlayerModelStorage<T>& Get() noexcept { return _model; }

private:
    PlayerModelStorage<T> _model;
};
