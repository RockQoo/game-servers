#include <gtest/gtest.h>

#include "Server/Core/Src/Base/StrongId.h"
#include "Server/Core/Src/Packet/ByteReader.h"
#include "Server/Core/Src/Packet/ByteWriter.h"

namespace
{
    using PlayerId = Core::StrongId<struct PlayerIdTag, int64_t>;
    using ZoneId = Core::StrongId<struct ZoneIdTag, uint32_t>;
    using SlotId = Core::StrongId<struct SlotIdTag, int32_t, -1>;

    // 타입을 나눈 의미가 컴파일 단계에서 지켜지는지: 다른 id·정수와 섞이지 않는다.
    static_assert(!std::is_convertible_v<int64_t, PlayerId>, "정수가 암묵적으로 id 가 되면 안 된다");
    static_assert(!std::is_convertible_v<PlayerId, int64_t>, "id 가 암묵적으로 정수가 되면 안 된다");
    static_assert(!std::is_assignable_v<PlayerId&, ZoneId>, "다른 종류 id 끼리 대입되면 안 된다");
    static_assert(!std::equality_comparable_with<PlayerId, ZoneId>, "다른 종류 id 끼리 비교되면 안 된다");
    // 와이어에 감싼 값 그대로 싣는 전제(ByteWriter 가 바이트째 복사한다)
    static_assert(std::is_trivially_copyable_v<PlayerId> && std::is_standard_layout_v<PlayerId>);
    static_assert(sizeof(PlayerId) == sizeof(int64_t));

    TEST(StrongIdTest, DefaultIsInvalid)
    {
        EXPECT_FALSE(PlayerId{}.IsValid());
        EXPECT_EQ(PlayerId{}.Value(), 0);
        EXPECT_TRUE(PlayerId{1}.IsValid());
    }

    TEST(StrongIdTest, CustomInvalidValue)
    {
        EXPECT_FALSE(SlotId{}.IsValid());
        EXPECT_EQ(SlotId{}.Value(), -1);
        EXPECT_TRUE(SlotId{0}.IsValid()) << "0 이 유효한 값인 id 는 무효값을 따로 정한다";
    }

    TEST(StrongIdTest, ComparesAndOrdersByValue)
    {
        EXPECT_EQ(PlayerId{7}, PlayerId{7});
        EXPECT_NE(PlayerId{7}, PlayerId{8});
        EXPECT_LT(PlayerId{7}, PlayerId{8});
    }

    TEST(StrongIdTest, WorksAsUnorderedMapKey)
    {
        std::unordered_map<PlayerId, std::string> names;
        names[PlayerId{1}] = "a";
        names[PlayerId{2}] = "b";
        EXPECT_EQ(names.at(PlayerId{2}), "b");
        EXPECT_EQ(std::hash<PlayerId>{}(PlayerId{42}), std::hash<int64_t>{}(42));
    }

    TEST(StrongIdTest, FormatsAsUnderlyingValue)
    {
        EXPECT_EQ(std::format("{}", PlayerId{123}), "123");
        EXPECT_EQ(std::format("{:>5}", ZoneId{3}), "    3");
    }

    TEST(StrongIdTest, RoundTripsThroughByteWriterAndReader)
    {
        Core::ByteWriter writer;
        writer << PlayerId{0x0102030405060708} << ZoneId{9};
        ASSERT_EQ(writer.Size(), sizeof(int64_t) + sizeof(uint32_t));

        Core::ByteReader reader(writer.Data());
        PlayerId player;
        ZoneId zone;
        reader >> player >> zone;
        ASSERT_TRUE(reader.IsValid());
        EXPECT_EQ(player, PlayerId{0x0102030405060708});
        EXPECT_EQ(zone, ZoneId{9});
    }
}
