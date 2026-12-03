#include <gtest/gtest.h>

#include "Server/Core/Src/Base/CoreException.h"
#include "Server/Core/Src/Packet/PacketBuffer.h"
#include "Server/Core/Src/Packet/PacketFramer.h"

namespace
{
    using Core::CoreException;
    using Core::ECoreErrorCode;
    using Core::PacketBuffer;
    using Core::BuildFrame;
    using Core::PacketHeader;

    [[nodiscard]] std::vector<byte> Bytes(const std::string_view text)
    {
        const auto* const begin = reinterpret_cast<const byte*>(text.data());
        return {begin, begin + text.size()};
    }

    TEST(BuildFrameTest, HeaderIsBodySizeThenIdLittleEndian)
    {
        const auto frame = BuildFrame(uint16_t{0x0A0B}, Bytes("abc"));
        ASSERT_EQ(frame.size(), PacketHeader::HeaderSize() + 3);
        EXPECT_EQ(frame[0], byte{3});
        EXPECT_EQ(frame[1], byte{0});
        EXPECT_EQ(frame[2], byte{0x0B});
        EXPECT_EQ(frame[3], byte{0x0A});
        EXPECT_EQ(frame[4], byte{'a'});
    }

    TEST(BuildFrameTest, EmptyAndMaxBodyAreAllowed)
    {
        EXPECT_EQ(BuildFrame(uint16_t{1}, {}).size(), PacketHeader::HeaderSize());
        const std::vector<byte> max(PacketHeader::MaxBodySize());
        EXPECT_EQ(BuildFrame(uint16_t{1}, max).size(), PacketHeader::HeaderSize() + PacketHeader::MaxBodySize());
    }

    TEST(BuildFrameTest, OversizedBodyThrows)
    {
        const std::vector<byte> tooBig(size_t{PacketHeader::MaxBodySize()} + 1);
        try
        {
            static_cast<void>(BuildFrame(uint16_t{1}, tooBig));
            FAIL() << "예외가 나야 한다";
        }
        catch (const CoreException& ex)
        {
            EXPECT_EQ(ex.Code(), ECoreErrorCode::PacketTooLarge);
        }
    }

    enum class ETestPacket : uint16_t
    {
        Ping = 0x1234,
    };

    TEST(BuildFrameTest, EnumOverloadUsesUnderlyingValue)
    {
        EXPECT_EQ(BuildFrame(ETestPacket::Ping, {}), BuildFrame(uint16_t{0x1234}, {}));
    }

    TEST(PacketBufferTest, ExtractsNothingUntilHeaderAndBodyArrive)
    {
        PacketBuffer buffer;
        const auto frame = BuildFrame(uint16_t{5}, Bytes("hello"));
        PacketHeader header{};
        std::vector<byte> payload;

        buffer.Append(std::span(frame).first(2));  // 헤더 반
        EXPECT_FALSE(buffer.TryExtract(header, payload));
        buffer.Append(std::span(frame).subspan(2, 4));  // 헤더 나머지 + 본문 2바이트
        EXPECT_FALSE(buffer.TryExtract(header, payload));
        buffer.Append(std::span(frame).subspan(6));
        ASSERT_TRUE(buffer.TryExtract(header, payload));

        EXPECT_EQ(header.id, 5);
        EXPECT_EQ(header.bodySize, 5);
        EXPECT_EQ(payload, Bytes("hello"));
        EXPECT_FALSE(buffer.TryExtract(header, payload));
    }

    // 받은 바이트가 한 바이트씩 오든, 여러 프레임이 한 번에 오든 같은 순서로 같은 프레임이 나온다.
    TEST(PacketBufferTest, ByteByByteAndCoalescedGiveSameFrames)
    {
        std::vector<byte> stream;
        for (uint16_t id = 0; id < 50; ++id)
        {
            const auto body = std::string(id * 3u, static_cast<char>('a' + id % 26));
            const auto frame = BuildFrame(id, Bytes(body));
            stream.insert(stream.end(), frame.begin(), frame.end());
        }

        const auto drain = [](PacketBuffer& buffer, std::vector<std::pair<uint16_t, size_t>>& out) {
            PacketHeader header{};
            std::vector<byte> payload;
            while (buffer.TryExtract(header, payload))
            {
                out.emplace_back(header.id, payload.size());
            }
        };

        PacketBuffer oneByOne;
        std::vector<std::pair<uint16_t, size_t>> fromBytes;
        for (const auto b : stream)
        {
            oneByOne.Append(std::span(&b, 1));
            drain(oneByOne, fromBytes);
        }

        PacketBuffer coalesced;
        std::vector<std::pair<uint16_t, size_t>> fromChunk;
        coalesced.Append(stream);
        drain(coalesced, fromChunk);

        ASSERT_EQ(fromBytes.size(), 50u);
        EXPECT_EQ(fromBytes, fromChunk);
        for (uint16_t id = 0; id < 50; ++id)
        {
            EXPECT_EQ(fromBytes[id], std::make_pair(id, size_t{id} * 3u));
        }
    }

    // 본문 크기가 상한을 넘는 헤더는 본문을 기다리지 않고 바로 끊는다(메모리를 무한히 쌓지 않는다).
    TEST(PacketBufferTest, OversizedHeaderThrowsImmediately)
    {
        PacketBuffer buffer;
        PacketHeader bad{};
        bad.bodySize = PacketHeader::MaxBodySize() + 1;
        bad.id = 1;
        buffer.Append(std::span(reinterpret_cast<const byte*>(&bad), sizeof(bad)));

        PacketHeader header{};
        std::vector<byte> payload;
        EXPECT_THROW(static_cast<void>(buffer.TryExtract(header, payload)), CoreException);
    }

    // 오래 쓰면서 앞부분을 당겨 오는(Compact) 경로를 많이 지나도 내용이 깨지지 않는다.
    TEST(PacketBufferTest, LongRunWithPartialFramesStaysConsistent)
    {
        PacketBuffer buffer;
        std::vector<byte> pending;
        uint32_t nextToSend = 0;
        uint32_t nextExpected = 0;
        for (int32_t round = 0; round < 2'000; ++round)
        {
            // 프레임 3개를 만들어 쌓고, 7바이트씩 끊어 넣는다(프레임 경계와 어긋나게)
            for (int32_t i = 0; i < 3; ++i)
            {
                std::array<byte, sizeof(uint32_t)> body{};
                std::memcpy(body.data(), &nextToSend, sizeof(nextToSend));
                const auto frame = BuildFrame(uint16_t{9}, body);
                pending.insert(pending.end(), frame.begin(), frame.end());
                ++nextToSend;
            }
            while (pending.size() >= 7)
            {
                buffer.Append(std::span(pending).first(7));
                pending.erase(pending.begin(), pending.begin() + 7);

                PacketHeader header{};
                std::vector<byte> payload;
                while (buffer.TryExtract(header, payload))
                {
                    uint32_t value{};
                    ASSERT_EQ(payload.size(), sizeof(value));
                    std::memcpy(&value, payload.data(), sizeof(value));
                    ASSERT_EQ(value, nextExpected) << "round=" << round;
                    ++nextExpected;
                }
            }
        }
        EXPECT_GT(nextExpected, 5'000u);
    }
}
