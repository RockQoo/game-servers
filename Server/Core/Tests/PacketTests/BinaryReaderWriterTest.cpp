#include <gtest/gtest.h>

#include "Server/Core/Src/Packet/BinaryReader.h"
#include "Server/Core/Src/Packet/BinaryWriter.h"

namespace
{
    using Core::BinaryReader;
    using Core::BinaryWriter;

#pragma pack(push, 1)
    struct Position
    {
        float x;
        float y;
    };
#pragma pack(pop)

    TEST(BinaryWriterTest, WritesLittleEndianBytesInOrder)
    {
        BinaryWriter writer;
        writer.Write(uint16_t{0x0102});
        writer.Write(uint32_t{0x03040506});
        const auto& bytes = writer.GetBuffer();

        ASSERT_EQ(bytes.size(), 6u);
        EXPECT_EQ(bytes[0], byte{0x02});
        EXPECT_EQ(bytes[1], byte{0x01});
        EXPECT_EQ(bytes[2], byte{0x06});
        EXPECT_EQ(bytes[5], byte{0x03});
    }

    TEST(BinaryWriterTest, StringIsLengthPrefixed)
    {
        BinaryWriter writer;
        writer.WriteString("안녕");  // UTF-8 6바이트
        ASSERT_EQ(writer.Size(), 2u + 6u);
        uint16_t length{};
        std::memcpy(&length, writer.GetBuffer().data(), sizeof(length));
        EXPECT_EQ(length, 6);
    }

    TEST(BinaryWriterTest, WriteAtPatchesEarlierBytes)
    {
        BinaryWriter writer;
        writer.Write(uint16_t{0});  // 나중에 채울 개수 자리
        writer.Write(int32_t{1});
        writer.Write(int32_t{2});
        writer.WriteAt(0, uint16_t{2});

        BinaryReader reader(writer.GetBuffer());
        uint16_t count{};
        ASSERT_TRUE(reader.Read(count));
        EXPECT_EQ(count, 2);
    }

    TEST(BinaryReaderWriterTest, RoundTripMixedFields)
    {
        BinaryWriter writer;
        writer.Write(int64_t{-5});
        writer.Write(Position{1.5f, -2.25f});
        writer.WriteString("chat line");
        writer.WriteString("");
        const std::array<byte, 3> raw{byte{1}, byte{2}, byte{3}};
        writer.WriteBytes(raw);

        const auto buffer = writer.MoveBuffer();
        BinaryReader reader(buffer);
        int64_t number{};
        Position position{};
        std::string text;
        std::string empty = "x";
        ASSERT_TRUE(reader.Read(number));
        ASSERT_TRUE(reader.Read(position));
        ASSERT_TRUE(reader.ReadString(text));
        ASSERT_TRUE(reader.ReadString(empty));
        const auto bytes = reader.ReadBytes(3);

        EXPECT_EQ(number, -5);
        EXPECT_FLOAT_EQ(position.x, 1.5f);
        EXPECT_FLOAT_EQ(position.y, -2.25f);
        EXPECT_EQ(text, "chat line");
        EXPECT_EQ(empty, "");
        ASSERT_TRUE(bytes.has_value());
        EXPECT_TRUE(std::ranges::equal(*bytes, raw));
        EXPECT_TRUE(reader.RemainingBytes().empty());
    }

    // 모자라면 false 이고 읽던 위치는 움직이지 않는다(그 뒤 더 작은 값을 읽으면 처음부터 읽힌다).
    TEST(BinaryReaderTest, ShortReadFailsWithoutAdvancing)
    {
        const std::array<byte, 3> data{byte{0x34}, byte{0x12}, byte{0xFF}};
        BinaryReader reader(data);
        uint32_t tooBig{};
        EXPECT_FALSE(reader.Read(tooBig));

        uint16_t fits{};
        ASSERT_TRUE(reader.Read(fits));
        EXPECT_EQ(fits, 0x1234);
        EXPECT_EQ(reader.RemainingBytes().size(), 1u);
    }

    // 길이가 남은 바이트보다 크다고 적힌 문자열(잘린 패킷, 조작된 패킷)은 읽지 않는다.
    TEST(BinaryReaderTest, StringLongerThanRemainingFails)
    {
        BinaryWriter writer;
        writer.Write(uint16_t{100});
        writer.WriteBytes(std::array<byte, 4>{});
        BinaryReader reader(writer.GetBuffer());
        std::string text;
        EXPECT_FALSE(reader.ReadString(text));
        EXPECT_TRUE(text.empty());
    }

    TEST(BinaryReaderTest, ReadBytesBeyondEndFails)
    {
        const std::array<byte, 2> data{};
        BinaryReader reader(data);
        EXPECT_FALSE(reader.ReadBytes(3).has_value());
        EXPECT_TRUE(reader.ReadBytes(2).has_value());
        EXPECT_TRUE(reader.ReadBytes(0).has_value()) << "0 바이트는 끝에서도 읽힌다";
    }
}
