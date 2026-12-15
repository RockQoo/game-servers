#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <string_view>

namespace Core
{
    // 설정 문자열 <-> enum 표. 읽기와 기동 로그가 같은 표를 보게 해 값 이름을 한 곳에만 적는다.
    template <typename TEnum>
    struct EnumName final
    {
        std::string_view name;
        TEnum value;
    };

    template <typename TEnum, size_t N>
    [[nodiscard]] constexpr std::optional<TEnum> FindEnum(const std::array<EnumName<TEnum>, N>& names,
                                                         const std::string_view name) noexcept
    {
        for (const auto& entry : names)
        {
            if (entry.name == name)
            {
                return entry.value;
            }
        }
        return std::nullopt;
    }

    // 표에 없는 값이면 빈 문자열.
    template <typename TEnum, size_t N>
    [[nodiscard]] constexpr std::string_view NameOf(const std::array<EnumName<TEnum>, N>& names,
                                                    const TEnum value) noexcept
    {
        for (const auto& entry : names)
        {
            if (entry.value == value)
            {
                return entry.name;
            }
        }
        return {};
    }
}
