#pragma once

#include <gtest/gtest.h>

#include <format>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "Server/Core/Src/Packet/ByteReader.h"
#include "Server/Core/Src/Packet/ByteWriter.h"
#include "Server/Common/Gen/Limit.h"

// 생성 바이트 테스트(Gen/*BytesTest.cpp)가 부른다. 같은 샘플·기대 바이트를 C# 생성 테스트(PacketBytes.Check)도 본다:
// 두 쪽이 생성기가 계산한 바이트와 같으면 서로도 같다.
namespace Tests
{
    // 생성기(Tools/CodeGen WireModel)가 패킷 예산을 이 두 상수로 계산하고(각각 - 봉투 18), 서버 설정 packet.* 의 최소도 이 값이다.
    static_assert(Common::kMaxClientSendBodyBytes == 65536, "limit.yml MaxClientSendBodyBytes -- 설정 최소·문서도 같이 고친다");
    static_assert(Common::kMaxFrameBodyBytes == 1048576, "limit.yml MaxFrameBodyBytes -- 설정 최소·문서도 같이 고친다");

    [[nodiscard]] inline std::string ToHex(const std::span<const std::byte> bytes)
    {
        std::string hex;
        hex.reserve(bytes.size() * 2);
        for (const auto value : bytes)
        {
            hex += std::format("{:02X}", std::to_integer<uint32_t>(value));
        }
        return hex;
    }

    [[nodiscard]] inline std::vector<std::byte> FromHex(const std::string_view hex)
    {
        const auto nibble = [](const char c) { return static_cast<uint32_t>(c <= '9' ? c - '0' : c - 'A' + 10); };
        std::vector<std::byte> bytes;
        for (size_t i = 0; i + 1 < hex.size(); i += 2)
        {
            bytes.push_back(static_cast<std::byte>((nibble(hex[i]) << 4) | nibble(hex[i + 1])));
        }
        return bytes;
    }

    // 쓰면 이 바이트 / 이 바이트를 읽어 다시 쓰면 같은 바이트 / 한 바이트 모자라면 읽기 실패 / 고정 크기면 kWireBytes 와 같음.
    template <typename T>
    void CheckWireBytes(const T& sample, const std::string_view expectedHex)
    {
        Core::ByteWriter writer;
        writer << sample;
        ASSERT_TRUE(writer.IsValid());
        EXPECT_EQ(ToHex(writer.TakeBuffer()), expectedHex) << "쓴 바이트";

        const auto expectedBytes = FromHex(expectedHex);
        T parsed{};
        Core::ByteReader reader(expectedBytes);
        reader >> parsed;
        ASSERT_TRUE(reader.IsValid()) << "기대 바이트를 못 읽었다";
        Core::ByteWriter again;
        again << parsed;
        EXPECT_EQ(ToHex(again.TakeBuffer()), expectedHex) << "읽어 다시 쓴 바이트";

        if (!expectedBytes.empty())
        {
            T cut{};
            Core::ByteReader shortReader(std::span(expectedBytes).first(expectedBytes.size() - 1));
            shortReader >> cut;
            EXPECT_FALSE(shortReader.IsValid()) << "한 바이트 모자란데 읽혔다";
        }

        if constexpr (requires { T::kWireBytes; })
        {
            EXPECT_EQ(expectedBytes.size(), T::kWireBytes) << "생성기가 계산한 고정 크기";
        }
    }
}
