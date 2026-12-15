#pragma once

#include <cstddef>
#include <string>
#include <string_view>

// 잘못된 입력(짝 안 맞는 서로게이트, 범위 밖, overlong, 잘린 바이트)은 고치지 않고 실패로 돌려준다.
namespace Core
{
    namespace Utf8Detail
    {
        inline constexpr int32_t kHighSurrogateFirst = 0xD800;
        inline constexpr int32_t kHighSurrogateLast = 0xDBFF;
        inline constexpr int32_t kLowSurrogateFirst = 0xDC00;
        inline constexpr int32_t kLowSurrogateLast = 0xDFFF;
        // BMP 밖(UTF-16 서로게이트 쌍, UTF-8 4바이트)의 첫 코드 포인트
        inline constexpr int32_t kSupplementaryFirst = 0x10000;
        // 서로게이트 하나가 싣는 비트 수와 그 마스크
        inline constexpr int32_t kSurrogatePayloadBits = 10;
        inline constexpr int32_t kSurrogatePayloadMask = 0x3FF;

        [[nodiscard]] constexpr char32_t CombineSurrogates(const char32_t high, const char32_t low) noexcept
        {
            return kSupplementaryFirst + ((high - kHighSurrogateFirst) << kSurrogatePayloadBits)
                   + (low - kLowSurrogateFirst);
        }
    }

    // 코드 포인트 하나를 UTF-8로 붙인다. 서로게이트 범위나 0x10FFFF를 넘으면 false.
    bool TryAppendUtf8(const char32_t codePoint, std::string& out);

    // in[pos]부터 UTF-8 코드 포인트 하나를 읽고 pos를 넘긴다. 잘못된 바이트면 false(pos는 그대로).
    bool TryDecodeCodePoint(const std::string_view in, std::size_t& pos, char32_t& codePoint);

    // 올바른 UTF-8인지 확인한다(overlong, 서로게이트, 범위 밖, 잘린 바이트를 거부).
    bool IsValidUtf8(const std::string_view in);

    // UTF-16(2바이트 문자) 또는 UTF-32(4바이트 문자) → UTF-8
    template <typename C>
    bool TryEncodeUtf8(const std::basic_string_view<C> in, std::string& out)
    {
        static_assert(sizeof(C) == sizeof(char16_t) || sizeof(C) == sizeof(char32_t), "UTF-16 또는 UTF-32 문자만 지원한다");
        out.clear();
        for (auto i = std::size_t{}; i < in.size(); ++i)
        {
            auto codePoint = static_cast<char32_t>(in[i]);
            if constexpr (sizeof(C) == sizeof(char16_t))
            {
                // 앞 서로게이트: 뒤 서로게이트와 짝을 이뤄야 한다
                if (codePoint >= Utf8Detail::kHighSurrogateFirst && codePoint <= Utf8Detail::kHighSurrogateLast)
                {
                    if (i + 1 >= in.size())
                    {
                        return false;
                    }
                    const auto low = static_cast<char32_t>(in[i + 1]);
                    if (low < Utf8Detail::kLowSurrogateFirst || low > Utf8Detail::kLowSurrogateLast)
                    {
                        return false;
                    }
                    codePoint = Utf8Detail::CombineSurrogates(codePoint, low);
                    ++i;
                }
            }
            // 홀로 남은 뒤 서로게이트도 여기서 걸린다
            if (!TryAppendUtf8(codePoint, out))
            {
                return false;
            }
        }
        return true;
    }

    // UTF-8 → UTF-16(2바이트 문자) 또는 UTF-32(4바이트 문자)
    template <typename C, typename Traits, typename Alloc>
    bool TryDecodeUtf8(const std::string_view in, std::basic_string<C, Traits, Alloc>& out)
    {
        static_assert(sizeof(C) == sizeof(char16_t) || sizeof(C) == sizeof(char32_t), "UTF-16 또는 UTF-32 문자만 지원한다");
        out.clear();
        auto pos = std::size_t{};
        while (pos < in.size())
        {
            auto codePoint = char32_t{};
            if (!TryDecodeCodePoint(in, pos, codePoint))
            {
                return false;
            }
            if constexpr (sizeof(C) == sizeof(char16_t))
            {
                // BMP 밖은 서로게이트 쌍으로
                if (codePoint >= Utf8Detail::kSupplementaryFirst)
                {
                    const auto offset = codePoint - Utf8Detail::kSupplementaryFirst;
                    out.push_back(static_cast<C>(Utf8Detail::kHighSurrogateFirst
                                                 + (offset >> Utf8Detail::kSurrogatePayloadBits)));
                    out.push_back(static_cast<C>(Utf8Detail::kLowSurrogateFirst
                                                 + (offset & Utf8Detail::kSurrogatePayloadMask)));
                    continue;
                }
            }
            out.push_back(static_cast<C>(codePoint));
        }
        return true;
    }
}
