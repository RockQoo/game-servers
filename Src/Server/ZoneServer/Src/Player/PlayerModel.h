#pragma once

#include "Unit/SlotArray.h"

#include "Server/Core/Src/Sync/RwLocked.h"

// Player 의 칸 배열(SlotArray) 번호. 모델을 늘리면 여기에 한 줄, 그 모델에 kSlot 한 줄, PlayerContents.cpp 의 static_assert 에 한 줄이다.
enum class EPlayerModel : uint8_t
{
    Mail,
    Currency,
    Bag,
    Level,
    Count,
};

template <typename T>
concept PlayerModelType = requires {
    { T::kSlot } -> std::convertible_to<EPlayerModel>;
};

// kIsLocked = true 인 모델만 RwLocked 로 담는다(이름이 있는지가 아니라 값을 본다). 아니면 그 사람 BASIC 레인 전용이다.
// 다른 레인에서 만지게 되면 kIsLocked = true 를 적는다: Player::Get 의 반환 타입이 바뀌어 호출부가 컴파일 오류로 드러난다.
template <PlayerModelType T>
using PlayerModelStorage =
    std::conditional_t<requires { requires static_cast<bool>(T::kIsLocked); }, Core::RwLocked<T>, T>;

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
