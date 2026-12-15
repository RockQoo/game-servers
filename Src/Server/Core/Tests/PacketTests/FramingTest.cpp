#include <gtest/gtest.h>

#include <cstdlib>
#include <new>
#include <random>

#include "Server/Core/Src/Base/CoreException.h"
#include "Server/Core/Src/Packet/PacketBuffer.h"
#include "Server/Core/Src/Packet/PacketFramer.h"

// 할당 실패 주입: 이 실행 파일(PacketTests)의 전역 operator new 를 바꿔 이 스레드의 다음 할당 하나를 bad_alloc 으로 실패시킨다.
// 주입이 없으면 malloc/free 그대로다. new[]·nothrow 판은 기본 구현이 이 operator new 를 부르고, 정렬 판(align_val_t)은 손대지 않는다.
namespace
{
    thread_local bool t_shouldFailNextAllocation = false;

    void FailNextAllocation() noexcept { t_shouldFailNextAllocation = true; }
    [[nodiscard]] bool IsAllocationFailurePending() noexcept { return t_shouldFailNextAllocation; }
    void StopFailingAllocations() noexcept { t_shouldFailNextAllocation = false; }
}

void* operator new(const std::size_t size)
{
    if (t_shouldFailNextAllocation)
    {
        t_shouldFailNextAllocation = false;
        throw std::bad_alloc();
    }
    if (void* const memory = std::malloc(size == 0 ? 1 : size))
    {
        return memory;
    }
    throw std::bad_alloc();
}

void operator delete(void* const memory) noexcept
{
    std::free(memory);
}

void operator delete(void* const memory, std::size_t) noexcept
{
    std::free(memory);
}

namespace
{
    using Core::CoreException;
    using Core::ECoreErrorCode;
    using Core::PacketBuffer;
    using Core::BuildFrame;
    using Core::PacketHeader;

    // 시험용 상한. 실제 값(64KB·1MB)은 서버 설정이 정하고 Core 는 숫자만 받는다.
    constexpr uint32_t kLimit = 1024 * 1024;

    [[nodiscard]] std::vector<byte> Bytes(const std::string_view text)
    {
        const auto* const begin = reinterpret_cast<const byte*>(text.data());
        return {begin, begin + text.size()};
    }

    // C# GameLink·PacketFrame 과 같은 형식이어야 한다.
    TEST(BuildFrameTest, HeaderIsBodySizeThenIdLittleEndian)
    {
        static_assert(PacketHeader::HeaderSize() == 6);
        const auto frameBytes = BuildFrame(uint16_t{0x0A0B}, Bytes("abc"), kLimit);
        ASSERT_EQ(frameBytes.size(), PacketHeader::HeaderSize() + 3);
        EXPECT_EQ(frameBytes[0], byte{3});
        EXPECT_EQ(frameBytes[1], byte{0});
        EXPECT_EQ(frameBytes[2], byte{0});
        EXPECT_EQ(frameBytes[3], byte{0});
        EXPECT_EQ(frameBytes[4], byte{0x0B});
        EXPECT_EQ(frameBytes[5], byte{0x0A});
        EXPECT_EQ(frameBytes[6], byte{'a'});
    }

    TEST(BuildFrameTest, BodySizeAbove16BitsIsEncodedInFourBytes)
    {
        const std::vector<byte> bodyBytes(0x012345);
        const auto frameBytes = BuildFrame(uint16_t{7}, bodyBytes, kLimit);
        ASSERT_EQ(frameBytes.size(), PacketHeader::HeaderSize() + bodyBytes.size());
        EXPECT_EQ(frameBytes[0], byte{0x45});
        EXPECT_EQ(frameBytes[1], byte{0x23});
        EXPECT_EQ(frameBytes[2], byte{0x01});
        EXPECT_EQ(frameBytes[3], byte{0x00});
    }

    TEST(BuildFrameTest, EmptyAndMaxBodyAreAllowed)
    {
        EXPECT_EQ(BuildFrame(uint16_t{1}, {}, kLimit).size(), PacketHeader::HeaderSize());
        const std::vector<byte> maxBytes(kLimit);
        EXPECT_EQ(BuildFrame(uint16_t{1}, maxBytes, kLimit).size(), PacketHeader::HeaderSize() + kLimit);
    }

    TEST(BuildFrameTest, OversizedBodyThrows)
    {
        const std::vector<byte> tooBigBytes(size_t{kLimit} + 1);
        try
        {
            static_cast<void>(BuildFrame(uint16_t{1}, tooBigBytes, kLimit));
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
        EXPECT_EQ(BuildFrame(ETestPacket::Ping, {}, kLimit), BuildFrame(uint16_t{0x1234}, {}, kLimit));
    }

    TEST(BuildFrameTest, LimitIsPerCall)
    {
        const std::vector<byte> bodyBytes(70'000);
        EXPECT_NO_THROW(static_cast<void>(BuildFrame(uint16_t{1}, bodyBytes, 1024 * 1024)));
        EXPECT_THROW(static_cast<void>(BuildFrame(uint16_t{1}, bodyBytes, 64 * 1024)), CoreException);
    }

    TEST(AppendFrameTest, AppendedFramesEqualConcatenatedBuildFrames)
    {
        std::vector<byte> expectedBytes = BuildFrame(uint16_t{3}, Bytes("abc"), kLimit);
        const auto secondBytes = BuildFrame(ETestPacket::Ping, Bytes("hello"), kLimit);
        expectedBytes.insert(expectedBytes.end(), secondBytes.begin(), secondBytes.end());

        std::vector<byte> frames;
        frames.reserve(expectedBytes.size());
        const auto* const buffer = frames.data();
        Core::AppendFrame(frames, uint16_t{3}, Bytes("abc"), kLimit);
        Core::AppendFrame(frames, ETestPacket::Ping, Bytes("hello"), kLimit);
        EXPECT_EQ(frames, expectedBytes);
        EXPECT_EQ(frames.data(), buffer) << "잡아 둔 버퍼 안에서 이어 쓴다(다시 할당하지 않는다)";
        EXPECT_TRUE(Core::IsFramedWithinLimit(frames, kLimit));
    }

    TEST(AppendFrameTest, OversizedBodyThrowsAndLeavesTheBufferAlone)
    {
        std::vector<byte> frames = BuildFrame(uint16_t{1}, Bytes("ok"), kLimit);
        const auto beforeBytes = frames;
        EXPECT_THROW(Core::AppendFrame(frames, uint16_t{2}, std::vector<byte>(size_t{kLimit} + 1), kLimit),
                     CoreException);
        EXPECT_EQ(frames, beforeBytes);
    }

    // 헤더와 본문을 따로 넣으면 헤더만 들어간 뒤 본문 재할당이 실패해 반쪽 프레임이 남는다(이어 쓰는 덩어리 전체가 깨진다).
    // 남은 용량을 헤더보다 크고 프레임보다 작게 만들어 첫 할당 하나를 실패시킨다.
    TEST(AppendFrameTest, AllocationFailureLeavesTheBufferAlone)
    {
        std::vector<byte> frames;
        frames.reserve(16);
        const auto prefixBytes = Bytes("abcd");
        frames.insert(frames.end(), prefixBytes.begin(), prefixBytes.end());
        ASSERT_GE(frames.capacity(), 4u + PacketHeader::HeaderSize()) << "헤더는 재할당 없이 들어갈 자리";
        const std::vector<byte> payloadBytes(frames.capacity() + 64);
        const auto beforeBytes = frames;

        FailNextAllocation();
        EXPECT_THROW(Core::AppendFrame(frames, uint16_t{2}, payloadBytes, kLimit), std::bad_alloc);
        EXPECT_FALSE(IsAllocationFailurePending()) << "주입한 실패가 쓰였다";
        StopFailingAllocations();

        EXPECT_EQ(frames, beforeBytes) << "반쪽 프레임이 남지 않는다";
    }

    TEST(FramesFitLimitTest, AcceptsAlignedFramesWithinTheLimit)
    {
        std::vector<byte> frames;
        for (const size_t size : {size_t{0}, size_t{10}, size_t{100}})
        {
            const auto frameBytes = BuildFrame(uint16_t{1}, std::vector<byte>(size), kLimit);
            frames.insert(frames.end(), frameBytes.begin(), frameBytes.end());
        }
        EXPECT_TRUE(Core::IsFramedWithinLimit(frames, 100));
        EXPECT_TRUE(Core::IsFramedWithinLimit({}, 100));
        EXPECT_FALSE(Core::IsFramedWithinLimit(frames, 99)) << "본문 하나가 상한을 넘는다";
        EXPECT_FALSE(Core::IsFramedWithinLimit(std::span(frames).first(frames.size() - 1), 100)) << "마지막 프레임이 잘렸다";
        EXPECT_FALSE(Core::IsFramedWithinLimit(std::span(frames).first(3), 100)) << "헤더가 잘렸다";
    }

    TEST(PacketBufferTest, ExtractsNothingUntilHeaderAndBodyArrive)
    {
        PacketBuffer buffer(kLimit);
        const auto frameBytes = BuildFrame(uint16_t{5}, Bytes("hello"), kLimit);
        PacketHeader header{};
        std::vector<byte> payloadBytes;

        // 헤더 반
        buffer.Append(std::span(frameBytes).first(3));
        EXPECT_FALSE(buffer.TryExtract(header, payloadBytes));
        // 헤더 나머지 + 본문 2바이트
        buffer.Append(std::span(frameBytes).subspan(3, 5));
        EXPECT_FALSE(buffer.TryExtract(header, payloadBytes));
        buffer.Append(std::span(frameBytes).subspan(8));
        ASSERT_TRUE(buffer.TryExtract(header, payloadBytes));

        EXPECT_EQ(header.id, 5);
        EXPECT_EQ(header.bodySize, 5);
        EXPECT_EQ(payloadBytes, Bytes("hello"));
        EXPECT_FALSE(buffer.TryExtract(header, payloadBytes));
    }

    TEST(PacketBufferTest, ByteByByteAndCoalescedGiveSameFrames)
    {
        std::vector<byte> streamBytes;
        for (uint16_t id = 0; id < 50; ++id)
        {
            const auto body = std::string(id * 3u, static_cast<char>('a' + id % 26));
            const auto frameBytes = BuildFrame(id, Bytes(body), kLimit);
            streamBytes.insert(streamBytes.end(), frameBytes.begin(), frameBytes.end());
        }

        const auto drain = [](PacketBuffer& buffer, std::vector<std::pair<uint16_t, size_t>>& outFrames) {
            PacketHeader header{};
            std::vector<byte> payloadBytes;
            while (buffer.TryExtract(header, payloadBytes))
            {
                outFrames.emplace_back(header.id, payloadBytes.size());
            }
        };

        PacketBuffer oneByOne(kLimit);
        std::vector<std::pair<uint16_t, size_t>> fromBytes;
        for (const auto b : streamBytes)
        {
            oneByOne.Append(std::span(&b, 1));
            drain(oneByOne, fromBytes);
        }

        PacketBuffer coalesced(kLimit);
        std::vector<std::pair<uint16_t, size_t>> fromChunkFrames;
        coalesced.Append(streamBytes);
        drain(coalesced, fromChunkFrames);

        ASSERT_EQ(fromBytes.size(), 50u);
        EXPECT_EQ(fromBytes, fromChunkFrames);
        for (uint16_t id = 0; id < 50; ++id)
        {
            EXPECT_EQ(fromBytes[id], std::make_pair(id, size_t{id} * 3u));
        }
    }

    TEST(PacketBufferTest, OversizedHeaderThrowsImmediately)
    {
        PacketBuffer buffer(kLimit);
        PacketHeader bad{};
        bad.bodySize = kLimit + 1;
        bad.id = 1;
        buffer.Append(std::span(reinterpret_cast<const byte*>(&bad), sizeof(bad)));

        PacketHeader header{};
        std::vector<byte> payloadBytes;
        EXPECT_THROW(static_cast<void>(buffer.TryExtract(header, payloadBytes)), CoreException);
    }

    TEST(PacketBufferTest, LimitIsPerBuffer)
    {
        const std::vector<byte> bodyBytes(64 * 1024 + 1, byte{0x5A});
        const auto frameBytes = BuildFrame(uint16_t{3}, bodyBytes, kLimit);

        PacketBuffer large(1024 * 1024);
        large.Append(frameBytes);
        PacketHeader header{};
        std::vector<byte> payloadBytes;
        ASSERT_TRUE(large.TryExtract(header, payloadBytes));
        EXPECT_EQ(header.bodySize, bodyBytes.size());
        EXPECT_EQ(payloadBytes, bodyBytes);

        PacketBuffer small(64 * 1024);
        small.Append(std::span(frameBytes).first(PacketHeader::HeaderSize()));
        EXPECT_THROW(static_cast<void>(small.TryExtract(header, payloadBytes)), CoreException) << "본문이 오기 전에 헤더만으로 끊는다";
    }

    TEST(PacketBufferTest, BodyEqualToTheLimitIsAccepted)
    {
        constexpr uint32_t kSmall = 4096;
        PacketBuffer buffer(kSmall);
        buffer.Append(BuildFrame(uint16_t{1}, std::vector<byte>(kSmall), kSmall));
        PacketHeader header{};
        std::vector<byte> payloadBytes;
        ASSERT_TRUE(buffer.TryExtract(header, payloadBytes));
        EXPECT_EQ(payloadBytes.size(), kSmall);
    }

    // 실제 수신처럼 조각으로 넣는다(Session 은 4096바이트씩 받는다).
    [[nodiscard]] int32_t FeedInChunks(PacketBuffer& buffer, const std::span<const byte> data, const size_t chunk)
    {
        int32_t extracted = 0;
        PacketHeader header{};
        std::vector<byte> payloadBytes;
        for (size_t offset = 0; offset < data.size(); offset += chunk)
        {
            buffer.Append(data.subspan(offset, std::min(chunk, data.size() - offset)));
            while (buffer.TryExtract(header, payloadBytes))
            {
                ++extracted;
            }
        }
        return extracted;
    }

    // 클라이언트 포트에서 상한대로 채운 프레임 하나로 연결이 끝날 때까지 약 68KB 를 쥐지 않게.
    TEST(PacketBufferTest, ReleasesMemoryWhenEmptyAfterALargeFrame)
    {
        constexpr uint32_t kClientLimit = 64 * 1024;
        PacketBuffer buffer(kClientLimit);
        const auto frameBytes = BuildFrame(uint16_t{1}, std::vector<byte>(kClientLimit), kClientLimit);
        ASSERT_EQ(FeedInChunks(buffer, frameBytes, 4096), 1);
        EXPECT_EQ(buffer.Capacity(), 0u) << "64KB 를 넘게 자란 버퍼는 다 비면 놓는다";

        // 놓은 뒤에도 그대로 다시 받는다
        ASSERT_EQ(FeedInChunks(buffer, frameBytes, 4096), 1);
        EXPECT_EQ(buffer.Capacity(), 0u);
    }

    // Session 이 한 번에 받는 크기(= PacketBuffer 가 한 번에 받는 조각의 최대).
    constexpr size_t kChunk = PacketBuffer::kMaxChunkBytes;
    static_assert(kChunk == 4096);

    struct FeedResult
    {
        // 용량이 커진 횟수(재할당·복사). 놓기(용량 0)는 세지 않는다
        int32_t growths{0};
        int32_t extracted{0};
        // 넣는 동안 가장 컸던 용량
        size_t maxCapacity{0};
    };

    // Session 처럼 Append 마다 TryExtract 로 다 꺼낸다. nextChunk(offset) 가 이번 조각 크기(1 ~ kChunk)를 돌려준다.
    template <typename TNextChunk>
    [[nodiscard]] FeedResult FeedWith(PacketBuffer& buffer, const std::span<const byte> data, TNextChunk nextChunk)
    {
        FeedResult result;
        PacketHeader header{};
        std::vector<byte> payloadBytes;
        size_t offset = 0;
        while (offset < data.size())
        {
            const auto size = std::min(nextChunk(offset), data.size() - offset);
            const auto before = buffer.Capacity();
            buffer.Append(data.subspan(offset, size));
            offset += size;
            if (buffer.Capacity() > before)
            {
                ++result.growths;
            }
            result.maxCapacity = std::max(result.maxCapacity, buffer.Capacity());
            while (buffer.TryExtract(header, payloadBytes))
            {
                ++result.extracted;
            }
        }
        return result;
    }

    [[nodiscard]] std::vector<byte> Concat(std::initializer_list<std::vector<byte>> parts)
    {
        std::vector<byte> bytes;
        for (const auto& partBytes : parts)
        {
            bytes.insert(bytes.end(), partBytes.begin(), partBytes.end());
        }
        return bytes;
    }

    [[nodiscard]] std::vector<byte> SmallFrames(const int32_t count)
    {
        std::vector<byte> bytes;
        for (int32_t i = 0; i < count; ++i)
        {
            const auto smallBytes = BuildFrame(uint16_t{3}, std::vector<byte>(100), kLimit);
            bytes.insert(bytes.end(), smallBytes.begin(), smallBytes.end());
        }
        return bytes;
    }

    constexpr auto kFixedChunk = [](size_t) { return kChunk; };

    // 4KB 조각마다 두 배씩 키우면 1MB 프레임 하나에 재할당·복사가 9번이고, 64KB 를 넘게 자란 버퍼는 비면 놓으므로
    // 큰 프레임마다 그것을 되풀이한다.
    TEST(PacketBufferTest, LargeFrameGrowsOnceToTheFrameSize)
    {
        PacketBuffer buffer(kLimit);
        const auto frameBytes = BuildFrame(uint16_t{1}, std::vector<byte>(kLimit), kLimit);
        auto result = FeedWith(buffer, frameBytes, kFixedChunk);
        EXPECT_EQ(result.growths, 1) << "1MB 프레임 하나에 한 번만 자란다";
        ASSERT_EQ(result.extracted, 1);
        EXPECT_EQ(buffer.Capacity(), 0u) << "64KB 를 넘게 자랐으니 다 비면 놓는다(정책 그대로)";

        // 놓은 뒤 다음 큰 프레임도 한 번
        result = FeedWith(buffer, frameBytes, kFixedChunk);
        EXPECT_EQ(result.growths, 1);
        ASSERT_EQ(result.extracted, 1);

        // 큰 프레임을 끝내는 조각에 다음 프레임 바이트가 붙어 와도 한 번 더 자라지 않는다
        auto streamBytes = BuildFrame(uint16_t{1}, std::vector<byte>(200'000), kLimit);
        const auto nextBytes = BuildFrame(uint16_t{2}, Bytes("next"), kLimit);
        streamBytes.insert(streamBytes.end(), nextBytes.begin(), nextBytes.end());
        result = FeedWith(buffer, streamBytes, kFixedChunk);
        EXPECT_EQ(result.growths, 1);
        ASSERT_EQ(result.extracted, 2);

        // 작은 프레임으로 이미 자란 버퍼에서, 작은 프레임들 뒤에 큰 프레임이 같은 조각으로 이어 와도(앞에 읽은 자리가 있다) 한 번
        PacketBuffer warm(kLimit);
        ASSERT_EQ(FeedWith(warm, SmallFrames(50), kFixedChunk).extracted, 50);
        auto mixedBytes = SmallFrames(10);
        const auto bigBytes = BuildFrame(uint16_t{4}, std::vector<byte>(300'000), kLimit);
        mixedBytes.insert(mixedBytes.end(), bigBytes.begin(), bigBytes.end());
        result = FeedWith(warm, mixedBytes, kFixedChunk);
        EXPECT_EQ(result.growths, 1);
        EXPECT_EQ(result.extracted, 11);
    }

    // 여유분을 '키울 때 들어온 조각 크기'로 잡으면 작은 첫 조각 뒤 끝 조각(다음 프레임이 붙음)에서 한 번 더 자란다.
    TEST(PacketBufferTest, LargeFrameGrowsOnceWhenTheFirstChunkIsSmall)
    {
        const auto frameBytes = BuildFrame(uint16_t{1}, std::vector<byte>(kLimit), kLimit);
        const auto streamBytes = Concat({frameBytes, BuildFrame(uint16_t{2}, std::vector<byte>(8'000), kLimit)});
        const auto frameSize = frameBytes.size();
        PacketBuffer buffer(kLimit);
        const auto result = FeedWith(buffer, streamBytes, [&](const size_t offset) -> size_t
        {
            if (offset == 0)
            {
                // 헤더 + 본문 4바이트만 먼저 완료
                return 10;
            }
            if (offset < frameSize - 1)
            {
                // 프레임 끝 1바이트 앞까지
                return std::min(kChunk, frameSize - 1 - offset);
            }
            // 남은 1바이트 + 다음 프레임 4095바이트를 한 조각으로
            return kChunk;
        });
        EXPECT_EQ(result.growths, 1) << "1MB 프레임 하나에 한 번만 자란다";
        EXPECT_EQ(result.extracted, 2);
        EXPECT_LE(result.maxCapacity, frameSize + kChunk);
    }

    // 헤더가 첫 조각에 다 들어 있는 경우만 본다(헤더가 조각에 갈려 크기를 모르는 동안의 키우기는 그 프레임 몫이 아니다).
    TEST(PacketBufferTest, LargeFrameGrowsOnceWithMixedChunkSizes)
    {
        const auto streamBytes = Concat({BuildFrame(uint16_t{1}, std::vector<byte>(kLimit), kLimit),
                                    BuildFrame(uint16_t{2}, std::vector<byte>(8'000), kLimit)});
        for (const size_t fixed : {size_t{1000}, size_t{1460}, size_t{3000}, size_t{4095}})
        {
            PacketBuffer buffer(kLimit);
            const auto result = FeedWith(buffer, streamBytes, [&](size_t) { return fixed; });
            EXPECT_EQ(result.growths, 1) << "조각 " << fixed;
            EXPECT_EQ(result.extracted, 2) << "조각 " << fixed;
        }
        for (uint32_t seed = 1; seed <= 50; ++seed)
        {
            std::mt19937 random(seed);
            std::uniform_int_distribution<size_t> any(1, kChunk);
            PacketBuffer buffer(kLimit);
            const auto result = FeedWith(buffer, streamBytes, [&](const size_t offset)
            {
                const auto size = any(random);
                return offset == 0 ? std::max(size, PacketHeader::HeaderSize()) : size;
            });
            EXPECT_EQ(result.growths, 1) << "seed " << seed;
            EXPECT_EQ(result.extracted, 2) << "seed " << seed;
            EXPECT_LE(result.maxCapacity, PacketHeader::HeaderSize() + kLimit + kChunk) << "seed " << seed;
        }
    }

    // 이 순서에서는 경계 조각이 이미 자란 버퍼 안에 들어가 큰 프레임이 맨 앞에 온 뒤 자란다(맨 앞 경로).
    // 맨 앞이 아닌 경로는 LargeFrameBehindAFinishingFrameGrowsOnce 가 본다.
    TEST(PacketBufferTest, ChunkAcrossASmallAndALargeFrameGrowsOnce)
    {
        const auto smallBytes = BuildFrame(uint16_t{1}, std::vector<byte>(4'000 - PacketHeader::HeaderSize()), kLimit);
        const auto streamBytes = Concat({smallBytes, BuildFrame(uint16_t{2}, std::vector<byte>(300'000), kLimit),
                                    BuildFrame(uint16_t{3}, std::vector<byte>(8'000), kLimit)});
        PacketBuffer buffer(kLimit);
        // 작은 프레임 앞부분만(이것으로 버퍼가 작은 프레임 + 조각 하나 = 8096 으로 자란다)
        buffer.Append(std::span(streamBytes).first(3'000));
        const auto result = FeedWith(buffer, std::span(streamBytes).subspan(3'000), kFixedChunk);
        EXPECT_EQ(result.growths, 1) << "작은 프레임 끝 + 큰 프레임 헤더가 한 조각으로 와도 큰 프레임에 한 번";
        EXPECT_EQ(result.extracted, 3);
    }

    // MakeRoom 의 frameStart > 0 경로: 키워야 하는 조각이 맨 앞 프레임을 끝내며 큰 프레임 헤더를 실어 온다.
    // 맨 앞 헤더만 보면 이 조각에서 한 번, 큰 프레임이 맨 앞에 온 뒤 한 번 더 자란다.
    TEST(PacketBufferTest, LargeFrameBehindAFinishingFrameGrowsOnce)
    {
        // 4134바이트 프레임 하나로 용량을 8230(4134 + 4096, 맨 앞 경로)으로 데운다. 64KB 이하라 비어도 남는다.
        PacketBuffer buffer(kLimit);
        const auto warmUpBytes = BuildFrame(uint16_t{3}, std::vector<byte>(4'134 - PacketHeader::HeaderSize()), kLimit);
        ASSERT_EQ(FeedWith(buffer, warmUpBytes, kFixedChunk).extracted, 1);
        ASSERT_EQ(buffer.Capacity(), 8'230u);

        // 7500바이트
        const auto headBytes = BuildFrame(uint16_t{1}, std::vector<byte>(7'500 - PacketHeader::HeaderSize()), kLimit);
        const auto bigBytes = BuildFrame(uint16_t{2}, std::vector<byte>(300'000), kLimit);
        const auto streamBytes = Concat({headBytes, bigBytes});
        // 4096 + 2904 = headBytes 앞 7000바이트(버퍼 안). 다음 4096 조각 = headBytes 남은 500 + bigBytes 앞 3596
        // -> 쌓인 7000 + 4096 > 8230 이라 키운다.
        const auto result = FeedWith(buffer, streamBytes, [](const size_t offset) -> size_t
        {
            return offset == kChunk ? 2'904 : kChunk;
        });
        EXPECT_EQ(result.growths, 1) << "맨 앞 프레임을 끝내는 조각에 실린 큰 프레임에 한 번";
        EXPECT_EQ(result.extracted, 2);
        EXPECT_EQ(result.maxCapacity, headBytes.size() + bigBytes.size() + kChunk) << "큰 프레임 끝(앞 프레임 포함) + 조각 하나";
    }

    // 연결 하나의 최악 메모리(어떤 조각 순서로도): 첫 조각을 작게, 끝 조각에 다음 프레임을 붙이는 악의적인 순서도 포함한다.
    TEST(PacketBufferTest, WorstCaseCapacityIsTheLimitPlusOneChunk)
    {
        constexpr uint32_t kClientLimit = 64 * 1024;
        // 69638
        constexpr size_t kWorst = PacketHeader::HeaderSize() + kClientLimit + kChunk;
        const auto frameBytes = BuildFrame(uint16_t{1}, std::vector<byte>(kClientLimit), kClientLimit);
        const auto frameSize = frameBytes.size();
        {
            const auto streamBytes =
                Concat({frameBytes, BuildFrame(uint16_t{2}, std::vector<byte>(8'000), kClientLimit)});
            PacketBuffer buffer(kClientLimit);
            const auto result = FeedWith(buffer, streamBytes, [&](const size_t offset) -> size_t
            {
                if (offset == 0)
                {
                    return 10;
                }
                if (offset < frameSize - 1)
                {
                    return std::min(kChunk, frameSize - 1 - offset);
                }
                return kChunk;
            });
            EXPECT_EQ(result.maxCapacity, kWorst);
            EXPECT_EQ(result.extracted, 2);
        }

        // 상한 안의 무작위 크기 프레임(작은 것·상한대로 채운 것 섞어)을 무작위 조각으로
        for (uint32_t seed = 1; seed <= 50; ++seed)
        {
            std::mt19937 random(seed);
            std::uniform_int_distribution<uint32_t> bodySize(0, kClientLimit);
            std::uniform_int_distribution<uint32_t> pick(0, 3);
            std::vector<byte> streamBytes;
            int32_t frames = 0;
            for (; frames < 30; ++frames)
            {
                const auto size = pick(random) == 0 ? kClientLimit
                                                    : (pick(random) == 0 ? bodySize(random) : bodySize(random) % 300);
                const auto oneBytes = BuildFrame(uint16_t{1}, std::vector<byte>(size), kClientLimit);
                streamBytes.insert(streamBytes.end(), oneBytes.begin(), oneBytes.end());
            }
            std::uniform_int_distribution<size_t> any(1, kChunk);
            PacketBuffer buffer(kClientLimit);
            const auto result = FeedWith(buffer, streamBytes, [&](size_t) { return any(random); });
            EXPECT_EQ(result.extracted, frames) << "seed " << seed;
            EXPECT_LE(result.maxCapacity, kWorst) << "seed " << seed;
        }
    }

    TEST(PacketBufferTest, OversizedHeaderDoesNotGrowTheBuffer)
    {
        PacketBuffer buffer(4096);
        const auto frameBytes = BuildFrame(uint16_t{1}, std::vector<byte>(100'000), kLimit);
        buffer.Append(std::span(frameBytes).first(4096));
        EXPECT_LE(buffer.Capacity(), 8192u);
        PacketHeader header{};
        std::vector<byte> payloadBytes;
        EXPECT_THROW(static_cast<void>(buffer.TryExtract(header, payloadBytes)), CoreException);
    }

    // 64KB 이하 버퍼는 비어도 둔다: 평소 수신마다 놓고 다시 잡지 않게.
    TEST(PacketBufferTest, KeepsMemoryWhenGrownBelowTheThreshold)
    {
        PacketBuffer buffer(kLimit);
        const auto frameBytes = BuildFrame(uint16_t{1}, std::vector<byte>(20'000), kLimit);
        ASSERT_EQ(FeedInChunks(buffer, frameBytes, 4096), 1);
        const auto kept = buffer.Capacity();
        EXPECT_GT(kept, 20'000u);
        EXPECT_LE(kept, 64u * 1024);
        ASSERT_EQ(FeedInChunks(buffer, frameBytes, 4096), 1);
        EXPECT_EQ(buffer.Capacity(), kept) << "같은 크기 프레임에 다시 잡지 않는다";
    }

    TEST(PacketBufferTest, KeepsPartialNextFrameAfterALargeFrame)
    {
        PacketBuffer buffer(kLimit);
        auto streamBytes = BuildFrame(uint16_t{1}, std::vector<byte>(200'000), kLimit);
        const auto nextBytes = BuildFrame(uint16_t{2}, Bytes("next"), kLimit);
        streamBytes.insert(streamBytes.end(), nextBytes.begin(), nextBytes.begin() + 3);
        ASSERT_EQ(FeedInChunks(buffer, streamBytes, 4096), 1);
        EXPECT_GT(buffer.Capacity(), 64u * 1024) << "남은 바이트가 있으면 놓지 않는다";

        buffer.Append(std::span(nextBytes).subspan(3));
        PacketHeader header{};
        std::vector<byte> payloadBytes;
        ASSERT_TRUE(buffer.TryExtract(header, payloadBytes));
        // pack(1) 필드라 값으로 꺼내 비교한다
        const uint16_t id = header.id;
        EXPECT_EQ(id, 2);
        EXPECT_EQ(payloadBytes, Bytes("next"));
        EXPECT_EQ(buffer.Capacity(), 0u) << "그 뒤 다 비면 놓는다";
    }

    // 앞부분을 당겨 오는 Compact 경로를 많이 지나게 한다.
    TEST(PacketBufferTest, LongRunWithPartialFramesStaysConsistent)
    {
        PacketBuffer buffer(kLimit);
        std::vector<byte> pendingBytes;
        uint32_t nextToSend = 0;
        uint32_t nextExpected = 0;
        for (int32_t round = 0; round < 2'000; ++round)
        {
            // 프레임 3개를 만들어 쌓고, 7바이트씩 끊어 넣는다(프레임 경계와 어긋나게)
            for (int32_t i = 0; i < 3; ++i)
            {
                std::array<byte, sizeof(uint32_t)> bodyBytes{};
                std::memcpy(bodyBytes.data(), &nextToSend, sizeof(nextToSend));
                const auto frameBytes = BuildFrame(uint16_t{9}, bodyBytes, kLimit);
                pendingBytes.insert(pendingBytes.end(), frameBytes.begin(), frameBytes.end());
                ++nextToSend;
            }
            while (pendingBytes.size() >= 7)
            {
                buffer.Append(std::span(pendingBytes).first(7));
                pendingBytes.erase(pendingBytes.begin(), pendingBytes.begin() + 7);

                PacketHeader header{};
                std::vector<byte> payloadBytes;
                while (buffer.TryExtract(header, payloadBytes))
                {
                    uint32_t value{};
                    ASSERT_EQ(payloadBytes.size(), sizeof(value));
                    std::memcpy(&value, payloadBytes.data(), sizeof(value));
                    ASSERT_EQ(value, nextExpected) << "round=" << round;
                    ++nextExpected;
                }
            }
        }
        EXPECT_GT(nextExpected, 5'000u);
    }
}
