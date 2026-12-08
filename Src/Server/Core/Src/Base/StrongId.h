#pragma once

#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>

namespace Core
{
    // 복사 생성자·소멸자를 선언하지 않는다(클래스 밖 `= default` 포함): trivially copyable 이 깨지면
    // id 전달이 조용히 메모리 경유로 바뀌고 와이어 포맷도 흔들린다.
    template <typename TTag, typename TValue, TValue kInvalidValue = TValue{}>
    class StrongId final
    {
    public:
        using ValueType = TValue;

        constexpr StrongId() noexcept = default;

        // explicit 이 이 클래스의 전부다: 암묵 변환을 허용하면 raw 정수가 흘러들어 타입을 나눈 의미가 사라진다.
        explicit constexpr StrongId(const TValue value) noexcept
            : _value(value)
        {
        }

        [[nodiscard]] constexpr bool IsValid() const noexcept { return _value != kInvalidValue; }

        // DB 인자 같은 경계에서만 쓴다(일반 로직에서 쓰면 이 클래스가 무의미). 직렬화는 `writer << id`.
        [[nodiscard]] constexpr TValue Value() const noexcept { return _value; }

        [[nodiscard]] constexpr bool operator==(const StrongId&) const noexcept = default;

        [[nodiscard]] constexpr auto operator<=>(const StrongId&) const noexcept = default;

    private:
        TValue _value{kInvalidValue};
    };
}

template <typename TTag, typename TValue, TValue kInvalidValue>
struct std::hash<Core::StrongId<TTag, TValue, kInvalidValue>>
{
    [[nodiscard]] size_t operator()(
        const Core::StrongId<TTag, TValue, kInvalidValue>& strongId) const noexcept
    {
        return std::hash<TValue>{}(strongId.Value());
    }
};

// 없으면 로그마다 `.Value()`를 붙여 "Value()는 경계에서만" 규율이 무너진다.
template <typename TTag, typename TValue, TValue kInvalidValue>
struct std::formatter<Core::StrongId<TTag, TValue, kInvalidValue>> : std::formatter<TValue>
{
    template <typename TContext>
    auto format(const Core::StrongId<TTag, TValue, kInvalidValue>& strongId, TContext& context) const
    {
        return std::formatter<TValue>::format(strongId.Value(), context);
    }
};
