#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <limits>
#include <list>
#include <map>
#include <memory_resource>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <vector>

#include "Server/Core/Src/Packet/ByteReader.h"
#include "Server/Core/Src/Packet/ByteWriter.h"

namespace
{
    enum class EJob : uint8_t
    {
        // enum 은 0 값을 둔다({} 로 만든 값이 유효하게)
        None = 0,
        Warrior = 1,
        Archer = 2,
    };

    struct Item
    {
        int32_t id{};
        std::string name{};

        SERIALIZE_FIELDS(id, name)
        bool operator==(const Item&) const = default;
    };

    struct Player
    {
        int32_t level{};
        EJob job{};
        std::string name{};
        std::vector<Item> items{};
        std::map<std::string, int32_t> stats{};

        SERIALIZE_FIELDS(level, job, name, items, stats)
        bool operator==(const Player&) const = default;
    };
}

TEST(ByteRW, PrimitivesRoundTrip)
{
    Core::ByteWriter writer;
    writer << int8_t{-1} << uint16_t{65535} << int32_t{-123456} << uint64_t{1ull << 40};
    writer << 3.5f << -0.25 << true << false << EJob::Archer;

    auto i8 = int8_t{};
    auto u16 = uint16_t{};
    auto i32 = int32_t{};
    auto u64 = uint64_t{};
    auto f = float{};
    auto d = double{};
    auto isTrueFlag = false;
    auto isFalseFlag = true;
    auto job = EJob::Warrior;
    Core::ByteReader reader(writer.Data());
    reader >> i8 >> u16 >> i32 >> u64 >> f >> d >> isTrueFlag >> isFalseFlag >> job;

    EXPECT_TRUE(reader.IsValid());
    EXPECT_EQ(i8, -1);
    EXPECT_EQ(u16, 65535);
    EXPECT_EQ(i32, -123456);
    EXPECT_EQ(u64, 1ull << 40);
    EXPECT_EQ(f, 3.5f);
    EXPECT_EQ(d, -0.25);
    EXPECT_TRUE(isTrueFlag);
    EXPECT_FALSE(isFalseFlag);
    EXPECT_EQ(job, EJob::Archer);
    EXPECT_EQ(reader.ReadPos(), reader.Size());
}

// 형식이 클라이언트(Protocol.cs)와 같아야 하므로 바이트 배치를 직접 확인한다.
TEST(ByteRW, LittleEndianLayout)
{
    Core::ByteWriter writer;
    writer << uint32_t{0x12345678} << true << EJob::Archer;

    const auto data = writer.Data();
    // enum은 기반 타입(uint8_t) 크기
    ASSERT_EQ(data.size(), 4u + 1u + 1u);
    EXPECT_EQ(data[0], std::byte{0x78});
    EXPECT_EQ(data[1], std::byte{0x56});
    EXPECT_EQ(data[2], std::byte{0x34});
    EXPECT_EQ(data[3], std::byte{0x12});
    EXPECT_EQ(data[4], std::byte{1});
    EXPECT_EQ(data[5], std::byte{2});
}

TEST(ByteRW, StringLayout)
{
    Core::ByteWriter writer;
    writer << std::string{"AB"} << std::string{"가"} << std::string{};

    const auto data = writer.Data();
    ASSERT_EQ(data.size(), (2u + 2u) + (2u + 3u) + 2u);
    // 길이 2
    EXPECT_EQ(data[0], std::byte{2});
    EXPECT_EQ(data[1], std::byte{0});
    EXPECT_EQ(data[2], std::byte{'A'});
    EXPECT_EQ(data[3], std::byte{'B'});
    // "가" = EA B0 80
    EXPECT_EQ(data[4], std::byte{3});
    EXPECT_EQ(data[6], std::byte{0xEA});
}

TEST(ByteRW, EverythingRoundTrip)
{
    const auto number = int32_t{42};
    const auto text = std::string{"안녕하세요"};
    const auto numbers = std::vector<int32_t>{1, 2, 3};
    const auto names = std::vector<std::string>{"a", "", "다"};
    const auto idNamePairs = std::map<int32_t, std::string>{{1, "one"}, {2, "two"}};
    const auto nameIdPairs = std::unordered_map<std::string, int32_t>{{"x", 10}, {"y", 20}};
    const Player player{
        .level = 10,
        .job = EJob::Archer,
        .name = "궁수",
        .items = {{1, "활"}, {2, "화살"}},
        .stats = {{"str", 5}, {"dex", 15}},
    };

    Core::ByteWriter writer;
    writer << number << text << numbers << names << idNamePairs << nameIdPairs << player;

    auto readNumber = int32_t{};
    auto readText = std::string{};
    auto readNumbers = std::vector<int32_t>{};
    auto readNames = std::vector<std::string>{};
    auto readIdNamePairs = std::map<int32_t, std::string>{};
    auto readNameIdPairs = std::unordered_map<std::string, int32_t>{};
    auto readPlayer = Player{};
    Core::ByteReader reader(writer.Data());
    reader >> readNumber >> readText >> readNumbers >> readNames >> readIdNamePairs >> readNameIdPairs >> readPlayer;

    ASSERT_TRUE(reader.IsValid());
    EXPECT_EQ(readNumber, number);
    EXPECT_EQ(readText, text);
    EXPECT_EQ(readNumbers, numbers);
    EXPECT_EQ(readNames, names);
    EXPECT_EQ(readIdNamePairs, idNamePairs);
    EXPECT_EQ(readNameIdPairs, nameIdPairs);
    EXPECT_EQ(readPlayer, player);
    // 남김없이 다 읽었다
    EXPECT_EQ(reader.ReadPos(), reader.Size());
}

TEST(ByteRW, ReadFromReceivedBytes)
{
    const std::byte receivedBytes[] = {std::byte{0x2A}, std::byte{0x00}, std::byte{0x00}, std::byte{0x00}};
    Core::ByteReader reader(receivedBytes);

    auto value = int32_t{};
    reader >> value;

    EXPECT_TRUE(reader.IsValid());
    EXPECT_EQ(value, 42);
}

TEST(ByteRW, BoolFromAnyNonZeroByte)
{
    const std::byte receivedBytes[] = {std::byte{0x7F}};
    Core::ByteReader reader(receivedBytes);

    auto isFlagSet = false;
    reader >> isFlagSet;

    EXPECT_TRUE(isFlagSet);
}

TEST(ByteRW, ReadPastEndFails)
{
    Core::ByteWriter writer;
    writer << uint16_t{7};

    auto tooBig = uint32_t{99};
    auto after = uint8_t{99};
    Core::ByteReader reader(writer.Data());
    reader >> tooBig >> after;

    EXPECT_FALSE(reader.IsValid());
    EXPECT_EQ(tooBig, 0u);
    EXPECT_EQ(after, 0u);
    // 실패한 읽기는 위치를 움직이지 않는다
    EXPECT_EQ(reader.ReadPos(), 0u);
}

// 거짓 개수로 큰 메모리를 잡지 않고 바로 실패해야 한다.
TEST(ByteRW, CountLargerThanRemainingFails)
{
    // 개수 65535, 실제 원소 1바이트
    const std::byte receivedBytes[] = {std::byte{0xFF}, std::byte{0xFF}, std::byte{1}};
    Core::ByteReader reader(receivedBytes);

    auto values = std::vector<uint8_t>{9};
    reader >> values;

    EXPECT_FALSE(reader.IsValid());
    EXPECT_TRUE(values.empty());
}

TEST(ByteRW, TruncatedObjectFails)
{
    Core::ByteWriter writer;
    writer << Player{.level = 1, .name = "전사", .items = {{1, "검"}}};
    const auto data = writer.Data();

    // 마지막 1바이트 잘림
    Core::ByteReader reader(data.first(data.size() - 1));
    auto player = Player{};
    reader >> player;

    EXPECT_FALSE(reader.IsValid());
}

TEST(ByteRW, TooLongStringFailsWrite)
{
    Core::ByteWriter writer;
    writer << std::string(Core::ByteWriter::kMaxCount + 1, 'a') << int32_t{1};

    EXPECT_FALSE(writer.IsValid());
    EXPECT_EQ(writer.Size(), 0u);
}

TEST(ByteRW, ClearKeepsCapacityForReuse)
{
    Core::ByteWriter writer;
    for (auto i = int32_t{0}; i < 100; ++i)
    {
        writer << std::numeric_limits<uint64_t>::max();
    }
    // 실패 상태 만들기
    writer << std::string(Core::ByteWriter::kMaxCount + 1, 'a');
    ASSERT_FALSE(writer.IsValid());

    const auto capacityBefore = writer.Capacity();
    ASSERT_GE(capacityBefore, 100u * sizeof(uint64_t));

    writer.Clear();

    EXPECT_EQ(writer.Capacity(), capacityBefore);
    EXPECT_EQ(writer.Size(), 0u);
    EXPECT_TRUE(writer.IsValid());
}

TEST(ByteRW, MultimapRoundTrip)
{
    const auto drops = std::multimap<int32_t, std::string>{{1, "검"}, {1, "방패"}, {2, "활"}};

    Core::ByteWriter writer;
    writer << drops;

    auto readDrops = std::multimap<int32_t, std::string>{};
    Core::ByteReader reader(writer.Data());
    reader >> readDrops;

    ASSERT_TRUE(reader.IsValid());
    EXPECT_EQ(readDrops, drops);
}

TEST(ByteRW, StringKindsWriteSameFormat)
{
    // 고정 버퍼: 널 문자 앞까지만
    const char buffer[8] = "ab";
    const char* pointer = "cd";

    Core::ByteWriter writer;
    writer << "리터럴" << pointer << std::string_view{"view"} << std::u8string{u8"유니"} << buffer;

    auto literal = std::string{};
    auto fromPointer = std::string{};
    auto fromView = std::string{};
    auto fromU8 = std::u8string{};
    auto fromBuffer = std::string{};
    Core::ByteReader reader(writer.Data());
    reader >> literal >> fromPointer >> fromView >> fromU8 >> fromBuffer;

    ASSERT_TRUE(reader.IsValid());
    EXPECT_EQ(literal, "리터럴");
    EXPECT_EQ(fromPointer, "cd");
    EXPECT_EQ(fromView, "view");
    // vcpkg gtest(C++17 빌드)에 u8string 출력 함수가 없어 EXPECT_EQ 대신
    EXPECT_TRUE(fromU8 == u8"유니");
    EXPECT_EQ(fromBuffer, "ab");
    EXPECT_EQ(reader.ReadPos(), reader.Size());
}

TEST(ByteRW, NullCStringFailsWrite)
{
    const char* nothing = nullptr;
    Core::ByteWriter writer;
    writer << nothing;

    EXPECT_FALSE(writer.IsValid());
}

// 😀(U+1F600)는 UTF-16에서 서로게이트 쌍, UTF-8에서 4바이트.
TEST(ByteRW, WideStringsAreWrittenAsUtf8)
{
    Core::ByteWriter utf8Writer;
    utf8Writer << std::string{"안녕😀"};

    Core::ByteWriter wideWriter;
    wideWriter << std::wstring{L"안녕😀"} << std::u16string{u"안녕😀"} << std::u32string{U"안녕😀"};

    const auto oneBytes = utf8Writer.Data();
    const auto allBytes = wideWriter.Data();
    ASSERT_EQ(allBytes.size(), oneBytes.size() * 3);
    for (auto i = std::size_t{}; i < 3; ++i)
    {
        EXPECT_TRUE(std::ranges::equal(allBytes.subspan(i * oneBytes.size(), oneBytes.size()), oneBytes));
    }

    auto wide = std::wstring{};
    auto utf16 = std::u16string{};
    auto utf32 = std::u32string{};
    Core::ByteReader reader(allBytes);
    reader >> wide >> utf16 >> utf32;

    ASSERT_TRUE(reader.IsValid());
    EXPECT_EQ(wide, L"안녕😀");
    EXPECT_EQ(utf16, u"안녕😀");
    EXPECT_EQ(utf32, U"안녕😀");
}

TEST(ByteRW, BrokenUtf16FailsWrite)
{
    const auto lonelyHigh = std::u16string{u'A', static_cast<char16_t>(0xD83D)};
    Core::ByteWriter writer;
    writer << lonelyHigh;

    EXPECT_FALSE(writer.IsValid());
}

// C0 AF = 슬래시를 2바이트로 쓴 overlong.
TEST(ByteRW, BrokenUtf8FailsWideRead)
{
    const std::byte receivedBytes[] = {std::byte{2}, std::byte{0}, std::byte{0xC0}, std::byte{0xAF}};
    Core::ByteReader reader(receivedBytes);

    auto value = std::wstring{L"x"};
    reader >> value;

    EXPECT_FALSE(reader.IsValid());
    EXPECT_TRUE(value.empty());
}

// 크기를 아는 range 는 모두 같은 형식(개수 + 원소)이라 서로 바꿔 읽는다.
TEST(ByteRW, SequenceContainersRoundTrip)
{
    const auto listValues = std::list<int32_t>{3, 1, 2};
    const auto dequeValues = std::deque<std::string>{"a", "b"};
    const auto setValues = std::set<int32_t>{5, 1, 3};
    const auto multisetValues = std::multiset<int32_t>{1, 1, 2};
    const auto unorderedSetValues = std::unordered_set<std::string>{"x", "y"};
    const auto flags = std::vector<bool>{true, false, true};
    const int32_t rawValues[] = {7, 8, 9};

    Core::ByteWriter writer;
    writer << listValues << dequeValues << setValues << multisetValues << unorderedSetValues << flags
           << std::span{rawValues};

    auto readListValues = std::list<int32_t>{};
    auto readDequeValues = std::deque<std::string>{};
    auto readSetValues = std::set<int32_t>{};
    auto readMultisetValues = std::multiset<int32_t>{};
    auto readUnorderedSetValues = std::unordered_set<std::string>{};
    auto readFlags = std::vector<bool>{};
    // span으로 쓴 것을 vector로 읽는다
    auto fromSpanValues = std::vector<int32_t>{};
    Core::ByteReader reader(writer.Data());
    reader >> readListValues >> readDequeValues >> readSetValues >> readMultisetValues >> readUnorderedSetValues
           >> readFlags >> fromSpanValues;

    ASSERT_TRUE(reader.IsValid());
    EXPECT_EQ(readListValues, listValues);
    EXPECT_EQ(readDequeValues, dequeValues);
    EXPECT_EQ(readSetValues, setValues);
    EXPECT_EQ(readMultisetValues, multisetValues);
    EXPECT_EQ(readUnorderedSetValues, unorderedSetValues);
    EXPECT_EQ(readFlags, flags);
    EXPECT_EQ(fromSpanValues, (std::vector<int32_t>{7, 8, 9}));
}

// 고정 배열도 개수를 써서 읽는 쪽 크기가 다르면 실패하게 한다.
TEST(ByteRW, FixedArraysRoundTripAndCheckCount)
{
    const auto stats = std::array<int16_t, 3>{{10, 20, 30}};
    const uint8_t slots[2] = {4, 5};

    Core::ByteWriter writer;
    writer << stats << slots;

    auto readStats = std::array<int16_t, 3>{};
    uint8_t readSlots[2] = {};
    Core::ByteReader reader(writer.Data());
    reader >> readStats >> readSlots;

    ASSERT_TRUE(reader.IsValid());
    EXPECT_EQ(readStats, stats);
    EXPECT_EQ(readSlots[0], 4);
    EXPECT_EQ(readSlots[1], 5);

    auto wrongSizeValues = std::array<int16_t, 4>{{1, 1, 1, 1}};
    Core::ByteReader mismatch(writer.Data());
    mismatch >> wrongSizeValues;

    EXPECT_FALSE(mismatch.IsValid());
    EXPECT_EQ(wrongSizeValues, (std::array<int16_t, 4>{}));
}

TEST(ByteRW, PairAndTupleRoundTrip)
{
    const auto position = std::pair<float, float>{1.5f, -2.0f};
    const auto record = std::tuple<int32_t, std::string, bool>{7, "기록", true};

    Core::ByteWriter writer;
    writer << position << record;

    auto readPosition = std::pair<float, float>{};
    auto readRecord = std::tuple<int32_t, std::string, bool>{};
    Core::ByteReader reader(writer.Data());
    reader >> readPosition >> readRecord;

    ASSERT_TRUE(reader.IsValid());
    EXPECT_EQ(readPosition, position);
    EXPECT_EQ(readRecord, record);
}

TEST(ByteRW, OptionalRoundTrip)
{
    const auto some = std::optional<std::string>{"있음"};
    const auto none = std::optional<int32_t>{};

    Core::ByteWriter writer;
    writer << some << none;

    auto readSome = std::optional<std::string>{};
    auto readNone = std::optional<int32_t>{99};
    Core::ByteReader reader(writer.Data());
    reader >> readSome >> readNone;

    ASSERT_TRUE(reader.IsValid());
    EXPECT_EQ(readSome, some);
    EXPECT_FALSE(readNone.has_value());
    // 있음: bool + 길이 + "있음"(6바이트), 없음: bool만
    EXPECT_EQ(writer.Size(), (1u + 2u + 6u) + 1u);
}

TEST(ByteRW, VariantRoundTrip)
{
    using Reward = std::variant<std::monostate, int32_t, std::string>;
    const auto values = std::vector<Reward>{Reward{}, Reward{100}, Reward{"전설 검"}};

    Core::ByteWriter writer;
    writer << values;

    auto readValues = std::vector<Reward>{};
    Core::ByteReader reader(writer.Data());
    reader >> readValues;

    ASSERT_TRUE(reader.IsValid());
    EXPECT_EQ(readValues, values);
}

TEST(ByteRW, VariantBadIndexFails)
{
    const std::byte receivedBytes[] = {std::byte{5}, std::byte{0}, std::byte{0}, std::byte{0}, std::byte{0}};
    Core::ByteReader reader(receivedBytes);

    auto value = std::variant<int32_t, float>{3};
    reader >> value;

    EXPECT_FALSE(reader.IsValid());
    EXPECT_EQ(value.index(), 0u);
    EXPECT_EQ(std::get<0>(value), 0);
}

TEST(ByteRW, ChronoRoundTrip)
{
    using namespace std::chrono_literals;
    const auto cooldown = std::chrono::milliseconds{1500ms};
    const auto loginTime = std::chrono::system_clock::time_point{std::chrono::seconds{1'700'000'000}};

    Core::ByteWriter writer;
    writer << cooldown << loginTime;

    auto readCooldown = std::chrono::milliseconds{};
    auto readLoginTime = std::chrono::system_clock::time_point{};
    Core::ByteReader reader(writer.Data());
    reader >> readCooldown >> readLoginTime;

    ASSERT_TRUE(reader.IsValid());
    EXPECT_EQ(readCooldown, cooldown);
    EXPECT_EQ(readLoginTime, loginTime);
    // 둘 다 int64 틱 수
    EXPECT_EQ(writer.Size(), 8u + 8u);
}

TEST(ByteRW, DeeplyNestedRoundTrip)
{
    using Bag = std::map<std::string, std::vector<std::optional<Item>>>;
    using Places = std::unordered_map<int32_t, std::tuple<std::wstring, std::array<float, 2>>>;
    const auto bagItems = Bag{
        {"무기", {Item{1, "검"}, std::nullopt, Item{2, "활"}}},
        {"빈칸", {}},
    };
    const auto places = Places{
        {1, {L"마을", {{0.f, 1.f}}}},
    };

    Core::ByteWriter writer;
    writer << bagItems << places;

    auto readBagItems = Bag{};
    auto readPlaces = Places{};
    Core::ByteReader reader(writer.Data());
    reader >> readBagItems >> readPlaces;

    ASSERT_TRUE(reader.IsValid());
    EXPECT_EQ(readBagItems, bagItems);
    EXPECT_EQ(readPlaces, places);
}

TEST(ByteRW, TooLongWideStringFailsBeforeConvert)
{
    Core::ByteWriter writer;
    writer << std::wstring(Core::ByteWriter::kMaxCount + 1, L'a');

    EXPECT_FALSE(writer.IsValid());
    EXPECT_EQ(writer.Size(), 0u);
}

// 실패하면 모든 원소가 0이 된다.
TEST(ByteRW, MultiDimensionalArrayRoundTrip)
{
    const int32_t gridValues[2][2] = {{1, 2}, {3, 4}};
    Core::ByteWriter writer;
    writer << gridValues;

    int32_t readGridValues[2][2] = {};
    Core::ByteReader reader(writer.Data());
    reader >> readGridValues;

    ASSERT_TRUE(reader.IsValid());
    EXPECT_EQ(readGridValues[1][0], 3);

    const auto data = writer.Data();
    int32_t cutGridValues[2][2] = {{9, 9}, {9, 9}};
    Core::ByteReader cut(data.first(data.size() - 1));
    cut >> cutGridValues;

    EXPECT_FALSE(cut.IsValid());
    EXPECT_EQ(cutGridValues[0][0], 0);
    EXPECT_EQ(cutGridValues[1][1], 0);
}

TEST(ByteRW, PmrStringsRoundTrip)
{
    auto pool = std::pmr::monotonic_buffer_resource{};
    const auto name = std::pmr::string{"이름", &pool};
    const auto wide = std::pmr::wstring{L"넓은", &pool};

    Core::ByteWriter writer;
    writer << name << wide;

    auto readName = std::pmr::string{&pool};
    auto readWide = std::pmr::wstring{&pool};
    Core::ByteReader reader(writer.Data());
    reader >> readName >> readWide;

    ASSERT_TRUE(reader.IsValid());
    EXPECT_EQ(readName, name);
    EXPECT_EQ(readWide, wide);
}

namespace
{
    std::vector<std::byte> MakeStringPacket(const std::vector<uint8_t>& bytes)
    {
        auto packetBytes = std::vector<std::byte>{std::byte{static_cast<uint8_t>(bytes.size())}, std::byte{0}};
        for (const auto b : bytes)
        {
            packetBytes.push_back(std::byte{b});
        }
        return packetBytes;
    }
}

// 내용 판단(UTF-8 검사, 오류로 답하기)은 Reader 가 아니라 핸들러 몫이다.
TEST(ByteRW, BrokenUtf8IsReadAsIs)
{
    const auto brokenPackets = std::vector<std::vector<uint8_t>>{
        // overlong 슬래시 (필터 우회 공격에 쓰임)
        {0xC0, 0xAF},
        // 앞 바이트 없이 이어지는 바이트만
        {0x80},
        // 3바이트 문자가 잘림
        {0xEA, 0xB0},
        // UTF-16 서로게이트 영역(UTF-8에서 금지)
        {0xED, 0xA0, 0x80},
        // 0x10FFFF 초과
        {0xF4, 0x90, 0x80, 0x80},
        // UTF-8에 없는 바이트
        {0xFF},
    };
    for (const auto& bytes : brokenPackets)
    {
        const auto packetBytes = MakeStringPacket(bytes);
        Core::ByteReader reader(packetBytes);
        auto value = std::string{"x"};
        reader >> value;

        EXPECT_TRUE(reader.IsValid());
        EXPECT_EQ(value, std::string(bytes.begin(), bytes.end()));
        EXPECT_FALSE(Core::IsValidUtf8(value)) << "받는 쪽은 이것으로 거른다";
    }
}

TEST(ByteRW, ValidUtf8PassesStringRead)
{
    // "A가😀"
    const auto packetBytes = MakeStringPacket({'A', 0xEA, 0xB0, 0x80, 0xF0, 0x9F, 0x98, 0x80});
    Core::ByteReader reader(packetBytes);
    auto value = std::string{};
    reader >> value;

    ASSERT_TRUE(reader.IsValid());
    EXPECT_EQ(value, "A가😀");
}

TEST(ByteRW, BinaryBlobUsesByteVector)
{
    const auto blobBytes = std::vector<std::byte>{std::byte{0xFF}, std::byte{0xC0}, std::byte{0x00}};
    Core::ByteWriter writer;
    writer << blobBytes;

    auto readBlobBytes = std::vector<std::byte>{};
    Core::ByteReader reader(writer.Data());
    reader >> readBlobBytes;

    ASSERT_TRUE(reader.IsValid());
    EXPECT_EQ(readBlobBytes, blobBytes);
}

// 고정 배열로 쓰면 널 문자와 원시 코드 단위가 들어가 다음 필드가 어긋난다.
TEST(ByteRW, UnicodeLiteralsWriteAsStrings)
{
    Core::ByteWriter fromLiterals;
    fromLiterals << u8"가" << L"가" << u"가" << U"가" << int8_t{7};

    Core::ByteWriter fromStrings;
    fromStrings << std::string{"가"} << std::string{"가"} << std::string{"가"} << std::string{"가"} << int8_t{7};

    ASSERT_TRUE(fromLiterals.IsValid());
    EXPECT_TRUE(std::ranges::equal(fromLiterals.Data(), fromStrings.Data()));
}

TEST(ByteRW, CStringLengthLimit)
{
    const auto exact = std::string(Core::ByteWriter::kMaxCount, 'a');
    const auto tooLong = std::string(Core::ByteWriter::kMaxCount + 1, 'a');

    Core::ByteWriter ok;
    ok << exact.c_str();
    EXPECT_TRUE(ok.IsValid());
    EXPECT_EQ(ok.Size(), 2u + Core::ByteWriter::kMaxCount);

    Core::ByteWriter fail;
    fail << tooLong.c_str();
    EXPECT_FALSE(fail.IsValid());
    EXPECT_EQ(fail.Size(), 0u);
}

namespace
{
    // 받은 할당 중 가장 큰 크기를 적는 메모리 자원(실제 할당은 기본 자원에 맡긴다)
    class LargestAllocationResource final : public std::pmr::memory_resource
    {
    public:
        [[nodiscard]] std::size_t Largest() const noexcept { return _largest; }

    private:
        void* do_allocate(const std::size_t bytes, const std::size_t alignment) override
        {
            _largest = std::max(_largest, bytes);
            return std::pmr::new_delete_resource()->allocate(bytes, alignment);
        }

        void do_deallocate(void* p, const std::size_t bytes, const std::size_t alignment) override
        {
            std::pmr::new_delete_resource()->deallocate(p, bytes, alignment);
        }

        [[nodiscard]] bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override
        {
            return this == &other;
        }

        std::size_t _largest{};
    };
}

TEST(ByteRW, NonBlittableSequenceDoesNotReserveMoreThanRemaining)
{
    constexpr auto kCount = std::size_t{1000};
    auto receivedBytes = std::vector<std::byte>(2 + kCount);
    // 개수 1000(남은 바이트와 같아 ReadCount 는 통과)
    receivedBytes[0] = std::byte{kCount & 0xFF};
    receivedBytes[1] = std::byte{kCount >> 8};
    // 첫 원소의 길이 65535 → 바이트가 모자라 실패
    receivedBytes[2] = std::byte{0xFF};
    receivedBytes[3] = std::byte{0xFF};
    Core::ByteReader reader(receivedBytes);

    auto resource = LargestAllocationResource{};
    auto values = std::pmr::vector<std::string>{&resource};
    reader >> values;

    EXPECT_FALSE(reader.IsValid());
    EXPECT_TRUE(values.empty());
    // 미리 잡는 메모리는 남은 바이트(1000)를 넘지 않는다
    EXPECT_LE(resource.Largest(), kCount);
}
