#pragma once

#include "Server/Core/Src/Sync/RwLocked.h"

// 플레이어 콘텐츠 모델이 들어가는 칸(Unit 의 EUnitComponent 와 같은 모양, Unit/UnitComponent.h). **칸 번호가 곧 배열 인덱스다** --
// 모델마다 자기 칸(kSlot)을 알고 있어서 꺼낼 때 검색 없이 바로 찾는다. 모델을 늘리면 여기에 한 줄, 그 모델에 kSlot 한 줄이다.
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

// 모델 목록이 칸마다 꼭 하나씩인가(겹침도 빠짐도 없다). Player::SlotOf 가 칸 번호만 보고 static_cast 하므로 두 모델이 같은 칸을 가리키면
// 다른 타입으로 읽게 된다 -- concept 는 그것을 막지 못해서 모델 목록을 static_assert 로 지킨다(PlayerContents.cpp, 리뷰 C1-03).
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

// **`static constexpr bool kLocked = true;` 를 적은 모델만 RwLocked 로 담는다**(지금은 여러 레인이 만지는 우편함뿐). 적지 않았거나
// false 로 적은 모델은 그 사람의 BASIC 레인에서만 만지고 값 그대로 담는다(이름이 있는지가 아니라 값을 본다, 리뷰 C1-01). 다른 레인에서
// 만지게 되면 kLocked = true 를 적는다 -- Player::Get 이 돌려주는 타입이 바뀌어 호출부가 컴파일 오류로 드러난다.
template <PlayerModelType T>
using PlayerModelStorage = std::conditional_t<requires { requires static_cast<bool>(T::kLocked); }, Core::RwLocked<T>, T>;

// 칸 하나. 종류가 다른 모델을 한 배열에 담으려고 기반 클래스를 둔다(가상 소멸자만).
class IPlayerModelSlot
{
public:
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
