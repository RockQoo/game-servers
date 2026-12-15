#include "pch.h"
#include "Server/Core/Src/Base/Utf8.h"

namespace Core
{
    namespace
    {
        constexpr char32_t kMaxCodePoint{0x10FFFF};

        // 1바이트(ASCII)로 쓰는 코드 포인트의 끝(미포함) = 2바이트의 첫 코드 포인트
        constexpr int32_t kOneByteEnd = 0x80;
        // 2바이트로 쓰는 코드 포인트의 끝(미포함) = 3바이트의 첫 코드 포인트. 3바이트의 끝은 Utf8Detail::kSupplementaryFirst.
        constexpr int32_t kTwoByteEnd = 0x800;

        // 선두 바이트: 표시 비트(Tag)를 Mask 로 가려 길이를 알고, 남은 비트(PayloadMask)가 코드 포인트 앞부분이다.
        constexpr int32_t kTwoByteTag = 0xC0;
        constexpr int32_t kTwoByteTagMask = 0xE0;
        constexpr int32_t kTwoBytePayloadMask = 0x1F;
        constexpr int32_t kThreeByteTag = 0xE0;
        constexpr int32_t kThreeByteTagMask = 0xF0;
        constexpr int32_t kThreeBytePayloadMask = 0x0F;
        constexpr int32_t kFourByteTag = 0xF0;
        constexpr int32_t kFourByteTagMask = 0xF8;
        constexpr int32_t kFourBytePayloadMask = 0x07;
        constexpr int32_t kThreeByteLength = 3;
        constexpr int32_t kFourByteLength = 4;

        // 뒤따르는 바이트 10xxxxxx: 하나에 6비트씩 싣는다.
        constexpr int32_t kTrailTag = 0x80;
        constexpr int32_t kTrailTagMask = 0xC0;
        constexpr int32_t kTrailMask = 0x3F;
        constexpr int32_t kTrailBits = 6;
        constexpr int32_t kTwoTrailBits = 12;
        constexpr int32_t kThreeTrailBits = 18;

        bool IsSurrogate(const char32_t codePoint)
        {
            return codePoint >= Utf8Detail::kHighSurrogateFirst && codePoint <= Utf8Detail::kLowSurrogateLast;
        }
    }

    bool TryAppendUtf8(const char32_t codePoint, std::string& out)
    {
        if (codePoint > kMaxCodePoint || IsSurrogate(codePoint))
        {
            return false;
        }

        if (codePoint < kOneByteEnd)
        {
            out.push_back(static_cast<char>(codePoint));
        }
        else if (codePoint < kTwoByteEnd)
        {
            out.push_back(static_cast<char>(kTwoByteTag | (codePoint >> kTrailBits)));
            out.push_back(static_cast<char>(kTrailTag | (codePoint & kTrailMask)));
        }
        else if (codePoint < Utf8Detail::kSupplementaryFirst)
        {
            out.push_back(static_cast<char>(kThreeByteTag | (codePoint >> kTwoTrailBits)));
            out.push_back(static_cast<char>(kTrailTag | ((codePoint >> kTrailBits) & kTrailMask)));
            out.push_back(static_cast<char>(kTrailTag | (codePoint & kTrailMask)));
        }
        else
        {
            out.push_back(static_cast<char>(kFourByteTag | (codePoint >> kThreeTrailBits)));
            out.push_back(static_cast<char>(kTrailTag | ((codePoint >> kTwoTrailBits) & kTrailMask)));
            out.push_back(static_cast<char>(kTrailTag | ((codePoint >> kTrailBits) & kTrailMask)));
            out.push_back(static_cast<char>(kTrailTag | (codePoint & kTrailMask)));
        }
        return true;
    }

    bool TryDecodeCodePoint(const std::string_view in, std::size_t& pos, char32_t& codePoint)
    {
        const auto lead = static_cast<uint8_t>(in[pos]);
        if (lead < kOneByteEnd)
        {
            codePoint = lead;
            ++pos;
            return true;
        }

        // 길이별 최솟값보다 작으면 overlong(같은 문자를 길게 쓴 것)이라 거부한다.
        auto length = std::size_t{};
        auto minimum = char32_t{};
        if ((lead & kTwoByteTagMask) == kTwoByteTag)
        {
            length = 2;
            codePoint = static_cast<char32_t>(lead & kTwoBytePayloadMask);
            minimum = kOneByteEnd;
        }
        else if ((lead & kThreeByteTagMask) == kThreeByteTag)
        {
            length = kThreeByteLength;
            codePoint = static_cast<char32_t>(lead & kThreeBytePayloadMask);
            minimum = kTwoByteEnd;
        }
        else if ((lead & kFourByteTagMask) == kFourByteTag)
        {
            length = kFourByteLength;
            codePoint = static_cast<char32_t>(lead & kFourBytePayloadMask);
            minimum = Utf8Detail::kSupplementaryFirst;
        }
        else
        {
            return false;
        }

        if (in.size() - pos < length)
        {
            return false;
        }
        for (auto i = std::size_t{1}; i < length; ++i)
        {
            const auto next = static_cast<uint8_t>(in[pos + i]);
            if ((next & kTrailTagMask) != kTrailTag)
            {
                return false;
            }
            codePoint = (codePoint << kTrailBits) | (next & kTrailMask);
        }

        if (codePoint < minimum || codePoint > kMaxCodePoint || IsSurrogate(codePoint))
        {
            return false;
        }
        pos += length;
        return true;
    }

    bool IsValidUtf8(const std::string_view in)
    {
        auto pos = std::size_t{};
        while (pos < in.size())
        {
            // ASCII는 함수 호출 없이 바로 넘긴다
            if (static_cast<uint8_t>(in[pos]) < kOneByteEnd)
            {
                ++pos;
                continue;
            }
            auto codePoint = char32_t{};
            if (!TryDecodeCodePoint(in, pos, codePoint))
            {
                return false;
            }
        }
        return true;
    }
}
