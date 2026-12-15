#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "Server/Core/Src/Packet/ByteReader.h"
#include "Server/Core/Src/Packet/ByteTraits.h"
#include "Server/Core/Src/Packet/ByteWriter.h"

// Core::Blittable 판별은 컴파일 때라 static_assert 로 본다.
namespace
{
    enum class EGrade : uint8_t
    {
        Normal,
        Rare,
    };

    // 빈틈 없음, 선언 순서대로
    struct Slot
    {
        uint32_t itemId{};
        uint32_t count{};
        uint64_t uid{};
        SERIALIZE_FIELDS(itemId, count, uid)
    };

    // 적은 순서가 선언 순서와 다르다 → 통째 복사하면 바이트가 달라진다
    struct Reordered
    {
        uint32_t itemId{};
        uint32_t count{};
        uint64_t uid{};
        SERIALIZE_FIELDS(count, itemId, uid)
    };

    // 필드 하나를 안 적었다
    struct Missing
    {
        uint32_t itemId{};
        uint32_t count{};
        uint64_t uid{};
        SERIALIZE_FIELDS(itemId, count)
    };

    // 같은 필드를 두 번(크기 합은 sizeof 와 같다)
    struct Duplicated
    {
        uint32_t a{};
        uint32_t b{};
        SERIALIZE_FIELDS(a, a)
    };

    // uint8 뒤에 빈틈 3바이트
    struct Padded
    {
        uint8_t kind{};
        uint32_t value{};
        SERIALIZE_FIELDS(kind, value)
    };

    struct WithBool
    {
        uint32_t id{};
        bool isLocked{};
        uint8_t reserved1{};
        uint16_t reserved2{};
        SERIALIZE_FIELDS(id, isLocked, reserved1, reserved2)
    };

    // float 도 된다
    struct Vec3
    {
        float x{};
        float y{};
        float z{};
        SERIALIZE_FIELDS(x, y, z)
    };

    // 통째 복사되는 구조체를 품은 구조체, enum
    struct Unit
    {
        Vec3 position{};
        EGrade grade{};
        uint8_t level{};
        uint16_t hp{};
        SERIALIZE_FIELDS(position, grade, level, hp)
    };

    // string 은 메모리 그대로 복사할 수 없다
    struct Named
    {
        uint32_t id{};
        std::string name{};
        SERIALIZE_FIELDS(id, name)
    };

    static_assert(Core::Blittable<int32_t>);
    static_assert(Core::Blittable<double>);
    static_assert(Core::Blittable<EGrade>);
    static_assert(!Core::Blittable<bool>);

    static_assert(Core::Blittable<Slot>);
    static_assert(Core::Blittable<Vec3>);
    static_assert(Core::Blittable<Unit>);
    static_assert(!Core::Blittable<Reordered>);
    static_assert(!Core::Blittable<Missing>);
    static_assert(!Core::Blittable<Duplicated>);
    static_assert(!Core::Blittable<Padded>);
    static_assert(!Core::Blittable<WithBool>);
    static_assert(!Core::Blittable<Named>);
}

namespace
{
    std::vector<std::byte> Bytes(const Core::ByteWriter& writer)
    {
        const auto data = writer.Data();
        return {data.begin(), data.end()};
    }
}

TEST(Blittable, BlockWriteMatchesFieldByFieldBytes)
{
    const auto slots = std::vector<Slot>{{.itemId = 1, .count = 2, .uid = 3}, {.itemId = 40, .count = 50, .uid = 60}};
    const auto units = std::array<Unit, 2>{
        Unit{.position = {1.5F, -2.0F, 3.25F}, .grade = EGrade::Rare, .level = 7, .hp = 900}, Unit{}};

    Core::ByteWriter block;
    block << slots << units << slots[1];

    Core::ByteWriter fields;
    fields << static_cast<uint16_t>(slots.size());
    for (const auto& slot : slots)
    {
        fields << slot.itemId << slot.count << slot.uid;
    }
    fields << static_cast<uint16_t>(units.size());
    for (const auto& unit : units)
    {
        fields << unit.position.x << unit.position.y << unit.position.z << unit.grade << unit.level << unit.hp;
    }
    fields << slots[1].itemId << slots[1].count << slots[1].uid;

    ASSERT_TRUE(block.IsValid());
    EXPECT_EQ(Bytes(block), Bytes(fields));
}

TEST(Blittable, BlockReadRoundTrips)
{
    const auto slots = std::vector<Slot>{{.itemId = 1, .count = 2, .uid = 3}, {.itemId = 40, .count = 50, .uid = 60}};
    const Vec3 points[3] = {{1.0F, 2.0F, 3.0F}, {4.0F, 5.0F, 6.0F}, {7.0F, 8.0F, 9.0F}};
    Core::ByteWriter writer;
    writer << slots << points;

    auto readSlots = std::vector<Slot>{};
    Vec3 readPoints[3]{};
    Core::ByteReader reader{writer.Data()};
    reader >> readSlots >> readPoints;

    ASSERT_TRUE(reader.IsValid());
    ASSERT_EQ(readSlots.size(), 2U);
    EXPECT_EQ(readSlots[1].uid, 60U);
    EXPECT_EQ(readPoints[2].z, 9.0F);
}

TEST(Blittable, ShortBufferFailsWithoutGrowing)
{
    const auto slots = std::vector<Slot>(4);
    Core::ByteWriter writer;
    writer << slots;
    const auto data = writer.Data();

    auto readSlots = std::vector<Slot>{};
    // 마지막 1바이트가 없다
    Core::ByteReader reader{data.first(data.size() - 1)};
    reader >> readSlots;

    EXPECT_FALSE(reader.IsValid());
    EXPECT_TRUE(readSlots.empty());
    EXPECT_EQ(readSlots.capacity(), 0U);
}
