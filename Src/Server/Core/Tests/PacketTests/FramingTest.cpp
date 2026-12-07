#include <gtest/gtest.h>

#include <cstdlib>
#include <new>
#include <random>

#include "Server/Core/Src/Base/CoreException.h"
#include "Server/Core/Src/Packet/PacketBuffer.h"
#include "Server/Core/Src/Packet/PacketFramer.h"

// 할당 실패 주입(재리뷰 3회 C1-01): 이 테스트 실행 파일(PacketTests)의 전역 operator new 를 바꿔, 이 스레드의 다음 할당 하나를
// std::bad_alloc 으로 실패시킨다. 주입이 없으면 malloc/free 그대로다(다른 테스트·스레드에는 닿지 않는다).
// new[]·nothrow 판은 기본 구현이 이 operator new 를 부르므로 따로 두지 않는다. 정렬 판(align_val_t)은 손대지 않는다.
namespace
{
    thread_local bool t_failNextAllocation = false;

    void FailNextAllocation() noexcept { t_failNextAllocation = true; }
    [[nodiscard]] bool AllocationFailurePending() noexcept { return t_failNextAllocation; }
    void StopFailingAllocations() noexcept { t_failNextAllocation = false; }
}

void* operator new(const std::size_t size)
{
    if (t_failNextAllocation)
    {
        t_failNextAllocation = false;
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

    // 헤더는 6바이트: [bodySize:4][id:2] 리틀 엔디안(C# GameLink·PacketFrame 과 같은 형식).
    TEST(BuildFrameTest, HeaderIsBodySizeThenIdLittleEndian)
    {
        static_assert(PacketHeader::HeaderSize() == 6);
        const auto frame = BuildFrame(uint16_t{0x0A0B}, Bytes("abc"), kLimit);
        ASSERT_EQ(frame.size(), PacketHeader::HeaderSize() + 3);
        EXPECT_EQ(frame[0], byte{3});
        EXPECT_EQ(frame[1], byte{0});
        EXPECT_EQ(frame[2], byte{0});
        EXPECT_EQ(frame[3], byte{0});
        EXPECT_EQ(frame[4], byte{0x0B});
        EXPECT_EQ(frame[5], byte{0x0A});
        EXPECT_EQ(frame[6], byte{'a'});
    }

    // 길이가 uint16 을 넘어도(옛 헤더의 끝 65535) 네 바이트에 그대로 실린다.
    TEST(BuildFrameTest, BodySizeAbove16BitsIsEncodedInFourBytes)
    {
        const std::vector<byte> body(0x012345);
        const auto frame = BuildFrame(uint16_t{7}, body, kLimit);
        ASSERT_EQ(frame.size(), PacketHeader::HeaderSize() + body.size());
        EXPECT_EQ(frame[0], byte{0x45});
        EXPECT_EQ(frame[1], byte{0x23});
        EXPECT_EQ(frame[2], byte{0x01});
        EXPECT_EQ(frame[3], byte{0x00});
    }

    TEST(BuildFrameTest, EmptyAndMaxBodyAreAllowed)
    {
        EXPECT_EQ(BuildFrame(uint16_t{1}, {}, kLimit).size(), PacketHeader::HeaderSize());
        const std::vector<byte> max(kLimit);
        EXPECT_EQ(BuildFrame(uint16_t{1}, max, kLimit).size(), PacketHeader::HeaderSize() + kLimit);
    }

    // 보내기 상한은 부르는 쪽이 준 값이다(연결마다 다르다). 한 바이트만 넘어도 던진다.
    TEST(BuildFrameTest, OversizedBodyThrows)
    {
        const std::vector<byte> tooBig(size_t{kLimit} + 1);
        try
        {
            static_cast<void>(BuildFrame(uint16_t{1}, tooBig, kLimit));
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

    // 같은 본문도 상한이 작은 연결에선 거절된다(클라이언트가 보내는 64KB 와 서버끼리 1MB 처럼 연결마다 다른 값).
    TEST(BuildFrameTest, LimitIsPerCall)
    {
        const std::vector<byte> body(70'000);
        EXPECT_NO_THROW(static_cast<void>(BuildFrame(uint16_t{1}, body, 1024 * 1024)));
        EXPECT_THROW(static_cast<void>(BuildFrame(uint16_t{1}, body, 64 * 1024)), CoreException);
    }

    // 이어 쓰기(재리뷰 2회 C1-03): 한 번 잡은 버퍼에 이어 쓴 덩어리가 BuildFrame 두 개를 이어 붙인 것과 바이트까지 같다.
    TEST(AppendFrameTest, AppendedFramesEqualConcatenatedBuildFrames)
    {
        std::vector<byte> expected = BuildFrame(uint16_t{3}, Bytes("abc"), kLimit);
        const auto second = BuildFrame(ETestPacket::Ping, Bytes("hello"), kLimit);
        expected.insert(expected.end(), second.begin(), second.end());

        std::vector<byte> frames;
        frames.reserve(expected.size());
        const auto* const buffer = frames.data();
        Core::AppendFrame(frames, uint16_t{3}, Bytes("abc"), kLimit);
        Core::AppendFrame(frames, ETestPacket::Ping, Bytes("hello"), kLimit);
        EXPECT_EQ(frames, expected);
        EXPECT_EQ(frames.data(), buffer) << "잡아 둔 버퍼 안에서 이어 쓴다(다시 할당하지 않는다)";
        EXPECT_TRUE(Core::FramesFitLimit(frames, kLimit));
    }

    // 상한을 넘으면 던지고 앞에 쓴 것은 그대로 둔다.
    TEST(AppendFrameTest, OversizedBodyThrowsAndLeavesTheBufferAlone)
    {
        std::vector<byte> frames = BuildFrame(uint16_t{1}, Bytes("ok"), kLimit);
        const auto before = frames;
        EXPECT_THROW(Core::AppendFrame(frames, uint16_t{2}, std::vector<byte>(size_t{kLimit} + 1), kLimit), CoreException);
        EXPECT_EQ(frames, before);
    }

    // 재리뷰 3회 C1-01(2026-12-07, 5df0c25): 할당이 실패해도 out 은 그대로다(강한 보장). 전에는 헤더와 본문을 따로 insert 해서,
    // 남은 용량에 헤더(6)는 들어가고 본문에서 재할당이 실패하면 헤더만 붙은 반쪽 프레임이 남았다(이어 쓰는 덩어리 전체가 깨진다).
    // 남은 용량 = 헤더보다 크고 프레임보다 작게 만들어 첫 할당 하나를 실패시킨다(아래 FailNextAllocation, 이 실행 파일의 operator new).
    TEST(AppendFrameTest, AllocationFailureLeavesTheBufferAlone)
    {
        std::vector<byte> frames;
        frames.reserve(16);
        const auto prefix = Bytes("abcd");
        frames.insert(frames.end(), prefix.begin(), prefix.end());
        ASSERT_GE(frames.capacity(), 4u + PacketHeader::HeaderSize()) << "헤더는 재할당 없이 들어갈 자리";
        const std::vector<byte> payload(frames.capacity() + 64);
        const auto before = frames;

        FailNextAllocation();
        EXPECT_THROW(Core::AppendFrame(frames, uint16_t{2}, payload, kLimit), std::bad_alloc);
        EXPECT_FALSE(AllocationFailurePending()) << "주입한 실패가 쓰였다";
        StopFailingAllocations();

        EXPECT_EQ(frames, before) << "반쪽 프레임이 남지 않는다";
    }

    // 미리 만든 프레임 덩어리 검사(Session::SendFrames 가 쓴다): 경계가 맞고 본문이 모두 상한 안일 때만 참.
    TEST(FramesFitLimitTest, AcceptsAlignedFramesWithinTheLimit)
    {
        std::vector<byte> frames;
        for (const size_t size : {size_t{0}, size_t{10}, size_t{100}})
        {
            const auto frame = BuildFrame(uint16_t{1}, std::vector<byte>(size), kLimit);
            frames.insert(frames.end(), frame.begin(), frame.end());
        }
        EXPECT_TRUE(Core::FramesFitLimit(frames, 100));
        EXPECT_TRUE(Core::FramesFitLimit({}, 100));
        EXPECT_FALSE(Core::FramesFitLimit(frames, 99)) << "본문 하나가 상한을 넘는다";
        EXPECT_FALSE(Core::FramesFitLimit(std::span(frames).first(frames.size() - 1), 100)) << "마지막 프레임이 잘렸다";
        EXPECT_FALSE(Core::FramesFitLimit(std::span(frames).first(3), 100)) << "헤더가 잘렸다";
    }

    TEST(PacketBufferTest, ExtractsNothingUntilHeaderAndBodyArrive)
    {
        PacketBuffer buffer(kLimit);
        const auto frame = BuildFrame(uint16_t{5}, Bytes("hello"), kLimit);
        PacketHeader header{};
        std::vector<byte> payload;

        buffer.Append(std::span(frame).first(3));  // 헤더 반
        EXPECT_FALSE(buffer.TryExtract(header, payload));
        buffer.Append(std::span(frame).subspan(3, 5));  // 헤더 나머지 + 본문 2바이트
        EXPECT_FALSE(buffer.TryExtract(header, payload));
        buffer.Append(std::span(frame).subspan(8));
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
            const auto frame = BuildFrame(id, Bytes(body), kLimit);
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

        PacketBuffer oneByOne(kLimit);
        std::vector<std::pair<uint16_t, size_t>> fromBytes;
        for (const auto b : stream)
        {
            oneByOne.Append(std::span(&b, 1));
            drain(oneByOne, fromBytes);
        }

        PacketBuffer coalesced(kLimit);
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
        PacketBuffer buffer(kLimit);
        PacketHeader bad{};
        bad.bodySize = kLimit + 1;
        bad.id = 1;
        buffer.Append(std::span(reinterpret_cast<const byte*>(&bad), sizeof(bad)));

        PacketHeader header{};
        std::vector<byte> payload;
        EXPECT_THROW(static_cast<void>(buffer.TryExtract(header, payload)), CoreException);
    }

    // 상한은 버퍼마다다: 64KB 를 넘는 본문이 1MB 버퍼에선 나오고, 64KB 버퍼에선 헤더만 보고 던진다.
    TEST(PacketBufferTest, LimitIsPerBuffer)
    {
        const std::vector<byte> body(64 * 1024 + 1, byte{0x5A});
        const auto frame = BuildFrame(uint16_t{3}, body, kLimit);

        PacketBuffer large(1024 * 1024);
        large.Append(frame);
        PacketHeader header{};
        std::vector<byte> payload;
        ASSERT_TRUE(large.TryExtract(header, payload));
        EXPECT_EQ(header.bodySize, body.size());
        EXPECT_EQ(payload, body);

        PacketBuffer small(64 * 1024);
        small.Append(std::span(frame).first(PacketHeader::HeaderSize()));
        EXPECT_THROW(static_cast<void>(small.TryExtract(header, payload)), CoreException) << "본문이 오기 전에 헤더만으로 끊는다";
    }

    // 상한과 꼭 같은 본문은 받는다(경계 포함).
    TEST(PacketBufferTest, BodyEqualToTheLimitIsAccepted)
    {
        constexpr uint32_t kSmall = 4096;
        PacketBuffer buffer(kSmall);
        buffer.Append(BuildFrame(uint16_t{1}, std::vector<byte>(kSmall), kSmall));
        PacketHeader header{};
        std::vector<byte> payload;
        ASSERT_TRUE(buffer.TryExtract(header, payload));
        EXPECT_EQ(payload.size(), kSmall);
    }

    // 실제 수신(Session 은 4096바이트씩 받는다)처럼 조각으로 넣고, 꺼낸 프레임 수를 돌려준다.
    [[nodiscard]] int32_t FeedInChunks(PacketBuffer& buffer, const std::span<const byte> data, const size_t chunk)
    {
        int32_t extracted = 0;
        PacketHeader header{};
        std::vector<byte> payload;
        for (size_t offset = 0; offset < data.size(); offset += chunk)
        {
            buffer.Append(data.subspan(offset, std::min(chunk, data.size() - offset)));
            while (buffer.TryExtract(header, payload))
            {
                ++extracted;
            }
        }
        return extracted;
    }

    // 큰 프레임(64KB 를 넘게 자람) 하나를 받은 뒤 다 비면 메모리를 놓는다 -- 클라이언트 포트(받기 64KB)에서 상한대로 채운 프레임 하나로
    // 연결이 끝날 때까지 프레임 크기만큼(지금 약 68KB, 두 배씩 자라던 때 약 124KB) 쥐지 않게. 리뷰 C1-03 재현.
    TEST(PacketBufferTest, ReleasesMemoryWhenEmptyAfterALargeFrame)
    {
        constexpr uint32_t kClientLimit = 64 * 1024;
        PacketBuffer buffer(kClientLimit);
        const auto frame = BuildFrame(uint16_t{1}, std::vector<byte>(kClientLimit), kClientLimit);
        ASSERT_EQ(FeedInChunks(buffer, frame, 4096), 1);
        EXPECT_EQ(buffer.Capacity(), 0u) << "64KB 를 넘게 자란 버퍼는 다 비면 놓는다";

        // 놓은 뒤에도 그대로 다시 받는다
        ASSERT_EQ(FeedInChunks(buffer, frame, 4096), 1);
        EXPECT_EQ(buffer.Capacity(), 0u);
    }

    // Session 이 한 번에 받는 크기(= PacketBuffer 가 한 번에 받는 조각의 최대).
    constexpr size_t kChunk = PacketBuffer::kMaxChunkBytes;
    static_assert(kChunk == 4096);

    struct FeedResult
    {
        int32_t growths{0};       // 용량이 커진 횟수(재할당·복사). 놓기(용량 0)는 세지 않는다
        int32_t extracted{0};
        size_t maxCapacity{0};    // 넣는 동안 가장 컸던 용량
    };

    // 실제 IOCP 수신처럼 조각으로 넣으며(Append 마다 TryExtract 로 다 꺼낸다, Session 과 같다) 자란 횟수·꺼낸 수를 센다.
    // nextChunk(offset) 가 이번 조각 크기(1 ~ kChunk)를 돌려준다(고정 크기면 [](size_t) { return 4096; }).
    template <typename TNextChunk>
    [[nodiscard]] FeedResult FeedWith(PacketBuffer& buffer, const std::span<const byte> data, TNextChunk nextChunk)
    {
        FeedResult result;
        PacketHeader header{};
        std::vector<byte> payload;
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
            while (buffer.TryExtract(header, payload))
            {
                ++result.extracted;
            }
        }
        return result;
    }

    [[nodiscard]] std::vector<byte> Concat(std::initializer_list<std::vector<byte>> parts)
    {
        std::vector<byte> bytes;
        for (const auto& part : parts)
        {
            bytes.insert(bytes.end(), part.begin(), part.end());
        }
        return bytes;
    }

    // 본문 100바이트(프레임 106바이트) 작은 프레임 count 개를 이어 붙인다.
    [[nodiscard]] std::vector<byte> SmallFrames(const int32_t count)
    {
        std::vector<byte> bytes;
        for (int32_t i = 0; i < count; ++i)
        {
            const auto small = BuildFrame(uint16_t{3}, std::vector<byte>(100), kLimit);
            bytes.insert(bytes.end(), small.begin(), small.end());
        }
        return bytes;
    }

    constexpr auto kFixedChunk = [](size_t) { return kChunk; };

    // 큰 프레임은 헤더가 말하는 프레임 크기로 한 번에 자란다(클라이언트 FrameReader 와 같은 모양) -- 4KB 조각마다 두 배씩 키우면
    // 1MB 프레임 하나에 재할당·복사가 9번이고, 64KB 를 넘게 자란 버퍼는 비면 놓으므로 큰 프레임마다 그것을 되풀이한다. 재리뷰 C1-02 재현.
    TEST(PacketBufferTest, LargeFrameGrowsOnceToTheFrameSize)
    {
        PacketBuffer buffer(kLimit);
        const auto frame = BuildFrame(uint16_t{1}, std::vector<byte>(kLimit), kLimit);
        auto result = FeedWith(buffer, frame, kFixedChunk);
        EXPECT_EQ(result.growths, 1) << "1MB 프레임 하나에 한 번만 자란다";
        ASSERT_EQ(result.extracted, 1);
        EXPECT_EQ(buffer.Capacity(), 0u) << "64KB 를 넘게 자랐으니 다 비면 놓는다(정책 그대로)";

        // 놓은 뒤 다음 큰 프레임도 한 번
        result = FeedWith(buffer, frame, kFixedChunk);
        EXPECT_EQ(result.growths, 1);
        ASSERT_EQ(result.extracted, 1);

        // 큰 프레임을 끝내는 조각에 다음 프레임 바이트가 붙어 와도 한 번 더 자라지 않는다
        auto stream = BuildFrame(uint16_t{1}, std::vector<byte>(200'000), kLimit);
        const auto next = BuildFrame(uint16_t{2}, Bytes("next"), kLimit);
        stream.insert(stream.end(), next.begin(), next.end());
        result = FeedWith(buffer, stream, kFixedChunk);
        EXPECT_EQ(result.growths, 1);
        ASSERT_EQ(result.extracted, 2);

        // 작은 프레임으로 이미 자란 버퍼에서, 작은 프레임들 뒤에 큰 프레임이 같은 조각으로 이어 와도(앞에 읽은 자리가 있다) 한 번
        PacketBuffer warm(kLimit);
        ASSERT_EQ(FeedWith(warm, SmallFrames(50), kFixedChunk).extracted, 50);
        auto mixed = SmallFrames(10);
        const auto big = BuildFrame(uint16_t{4}, std::vector<byte>(300'000), kLimit);
        mixed.insert(mixed.end(), big.begin(), big.end());
        result = FeedWith(warm, mixed, kFixedChunk);
        EXPECT_EQ(result.growths, 1);
        EXPECT_EQ(result.extracted, 11);
    }

    // 큰 프레임의 첫 조각이 작고(헤더 + 본문 4바이트), 프레임을 끝내는 조각에 다음 프레임 바이트가 많이 붙어 와도 한 번만 자란다.
    // 여유분을 '키울 때 들어온 조각 크기'로 잡으면 끝 조각에서 두 배로 한 번 더 자란다. 재리뷰 2회 C1-01 재현.
    TEST(PacketBufferTest, LargeFrameGrowsOnceWhenTheFirstChunkIsSmall)
    {
        const auto frame = BuildFrame(uint16_t{1}, std::vector<byte>(kLimit), kLimit);
        const auto stream = Concat({frame, BuildFrame(uint16_t{2}, std::vector<byte>(8'000), kLimit)});
        const auto frameSize = frame.size();
        PacketBuffer buffer(kLimit);
        const auto result = FeedWith(buffer, stream, [&](const size_t offset) -> size_t
        {
            if (offset == 0)
            {
                return 10;   // 헤더 + 본문 4바이트만 먼저 완료
            }
            if (offset < frameSize - 1)
            {
                return std::min(kChunk, frameSize - 1 - offset);   // 프레임 끝 1바이트 앞까지
            }
            return kChunk;   // 남은 1바이트 + 다음 프레임 4095바이트를 한 조각으로
        });
        EXPECT_EQ(result.growths, 1) << "1MB 프레임 하나에 한 번만 자란다";
        EXPECT_EQ(result.extracted, 2);
        EXPECT_LE(result.maxCapacity, frameSize + kChunk);
    }

    // 조각 크기를 섞어도(고정 1000·1460·3000·4095, 무작위 1~4096) 큰 프레임 하나에 한 번만 자란다.
    // 헤더가 첫 조각에 다 들어 있는 경우다(헤더 6바이트가 조각에 갈려 크기를 모르는 동안의 키우기는 그 프레임 몫이 아니다).
    TEST(PacketBufferTest, LargeFrameGrowsOnceWithMixedChunkSizes)
    {
        const auto stream = Concat({BuildFrame(uint16_t{1}, std::vector<byte>(kLimit), kLimit),
                                    BuildFrame(uint16_t{2}, std::vector<byte>(8'000), kLimit)});
        for (const size_t fixed : {size_t{1000}, size_t{1460}, size_t{3000}, size_t{4095}})
        {
            PacketBuffer buffer(kLimit);
            const auto result = FeedWith(buffer, stream, [&](size_t) { return fixed; });
            EXPECT_EQ(result.growths, 1) << "조각 " << fixed;
            EXPECT_EQ(result.extracted, 2) << "조각 " << fixed;
        }
        for (uint32_t seed = 1; seed <= 50; ++seed)
        {
            std::mt19937 random(seed);
            std::uniform_int_distribution<size_t> any(1, kChunk);
            PacketBuffer buffer(kLimit);
            const auto result = FeedWith(buffer, stream, [&](const size_t offset)
            {
                const auto size = any(random);
                return offset == 0 ? std::max(size, PacketHeader::HeaderSize()) : size;
            });
            EXPECT_EQ(result.growths, 1) << "seed " << seed;
            EXPECT_EQ(result.extracted, 2) << "seed " << seed;
            EXPECT_LE(result.maxCapacity, PacketHeader::HeaderSize() + kLimit + kChunk) << "seed " << seed;
        }
    }

    // 작은 프레임을 끝내는 조각에 큰 프레임 헤더가 같이 와도(프레임 경계에 걸친 조각) 그 큰 프레임에는 한 번만 자란다.
    // 이 순서에서는 경계 조각이 이미 자란 버퍼(작은 프레임 + 조각 하나) 안에 들어가 큰 프레임은 맨 앞에 온 뒤 자란다(맨 앞 경로).
    // 맨 앞이 아닌 큰 프레임으로 자라는 경로는 아래 LargeFrameBehindAFinishingFrameGrowsOnce 가 본다.
    TEST(PacketBufferTest, ChunkAcrossASmallAndALargeFrameGrowsOnce)
    {
        const auto small = BuildFrame(uint16_t{1}, std::vector<byte>(4'000 - PacketHeader::HeaderSize()), kLimit);
        const auto stream = Concat({small, BuildFrame(uint16_t{2}, std::vector<byte>(300'000), kLimit),
                                    BuildFrame(uint16_t{3}, std::vector<byte>(8'000), kLimit)});
        PacketBuffer buffer(kLimit);
        buffer.Append(std::span(stream).first(3'000));   // 작은 프레임 앞부분만(이것으로 버퍼가 작은 프레임 + 조각 하나 = 8096 으로 자란다)
        const auto result = FeedWith(buffer, std::span(stream).subspan(3'000), kFixedChunk);
        EXPECT_EQ(result.growths, 1) << "작은 프레임 끝 + 큰 프레임 헤더가 한 조각으로 와도 큰 프레임에 한 번";
        EXPECT_EQ(result.extracted, 3);
    }

    // 키워야 하는 조각이 맨 앞 프레임을 끝내면서 큰 프레임 헤더를 실어 오면, 맨 앞 프레임을 건너뛰어 큰 프레임 끝 + 조각 하나로 한 번에 자란다
    // (MakeRoom 의 frameStart > 0 경로). 맨 앞 헤더만 보면 이 조각에서 두 배로 한 번, 큰 프레임이 맨 앞에 온 뒤 한 번 더 자란다
    // (확인: 루프를 맨 앞만 보게 바꾸면 이 테스트만 growths 2, 최대 용량 304102 로 실패한다). 재리뷰 3회 C1-01 재현.
    TEST(PacketBufferTest, LargeFrameBehindAFinishingFrameGrowsOnce)
    {
        // 4134바이트 프레임 하나로 용량을 8230(4134 + 4096, 맨 앞 경로)으로 데운다. 64KB 이하라 비어도 남는다.
        PacketBuffer buffer(kLimit);
        const auto warmUp = BuildFrame(uint16_t{3}, std::vector<byte>(4'134 - PacketHeader::HeaderSize()), kLimit);
        ASSERT_EQ(FeedWith(buffer, warmUp, kFixedChunk).extracted, 1);
        ASSERT_EQ(buffer.Capacity(), 8'230u);

        const auto head = BuildFrame(uint16_t{1}, std::vector<byte>(7'500 - PacketHeader::HeaderSize()), kLimit);   // 7500바이트
        const auto big = BuildFrame(uint16_t{2}, std::vector<byte>(300'000), kLimit);
        const auto stream = Concat({head, big});
        // 4096 + 2904 = head 앞 7000바이트(버퍼 안). 다음 4096 조각 = head 남은 500 + big 앞 3596 -> 쌓인 7000 + 4096 > 8230 이라 키운다.
        const auto result = FeedWith(buffer, stream, [](const size_t offset) -> size_t
        {
            return offset == kChunk ? 2'904 : kChunk;
        });
        EXPECT_EQ(result.growths, 1) << "맨 앞 프레임을 끝내는 조각에 실린 큰 프레임에 한 번";
        EXPECT_EQ(result.extracted, 2);
        EXPECT_EQ(result.maxCapacity, head.size() + big.size() + kChunk) << "큰 프레임 끝(앞 프레임 포함) + 조각 하나";
    }

    // 연결 하나의 최악 메모리: 받기 상한(64KB, 클라이언트 포트) 기준으로 어떤 조각 순서로도 '상한 + 헤더 + 조각 하나'를 넘지 않는다.
    // 첫 조각을 작게, 끝 조각에 다음 프레임을 붙이는 악의적인 순서(재리뷰 2회 C1-02, 고치기 전 131104)도 같다.
    TEST(PacketBufferTest, WorstCaseCapacityIsTheLimitPlusOneChunk)
    {
        constexpr uint32_t kClientLimit = 64 * 1024;
        constexpr size_t kWorst = PacketHeader::HeaderSize() + kClientLimit + kChunk;   // 69638
        const auto frame = BuildFrame(uint16_t{1}, std::vector<byte>(kClientLimit), kClientLimit);
        const auto frameSize = frame.size();
        {
            const auto stream = Concat({frame, BuildFrame(uint16_t{2}, std::vector<byte>(8'000), kClientLimit)});
            PacketBuffer buffer(kClientLimit);
            const auto result = FeedWith(buffer, stream, [&](const size_t offset) -> size_t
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
            std::vector<byte> stream;
            int32_t frames = 0;
            for (; frames < 30; ++frames)
            {
                const auto size = pick(random) == 0 ? kClientLimit : (pick(random) == 0 ? bodySize(random) : bodySize(random) % 300);
                const auto one = BuildFrame(uint16_t{1}, std::vector<byte>(size), kClientLimit);
                stream.insert(stream.end(), one.begin(), one.end());
            }
            std::uniform_int_distribution<size_t> any(1, kChunk);
            PacketBuffer buffer(kClientLimit);
            const auto result = FeedWith(buffer, stream, [&](size_t) { return any(random); });
            EXPECT_EQ(result.extracted, frames) << "seed " << seed;
            EXPECT_LE(result.maxCapacity, kWorst) << "seed " << seed;
        }
    }

    // 상한을 넘는 길이를 말하는 헤더로는 버퍼를 키우지 않는다(본문을 기다리기 전에 끊는다).
    TEST(PacketBufferTest, OversizedHeaderDoesNotGrowTheBuffer)
    {
        PacketBuffer buffer(4096);
        const auto frame = BuildFrame(uint16_t{1}, std::vector<byte>(100'000), kLimit);
        buffer.Append(std::span(frame).first(4096));
        EXPECT_LE(buffer.Capacity(), 8192u);
        PacketHeader header{};
        std::vector<byte> payload;
        EXPECT_THROW(static_cast<void>(buffer.TryExtract(header, payload)), CoreException);
    }

    // 64KB 이하로 자란 버퍼는 비어도 그대로 둔다(평소 수신마다 놓고 다시 잡지 않게).
    TEST(PacketBufferTest, KeepsMemoryWhenGrownBelowTheThreshold)
    {
        PacketBuffer buffer(kLimit);
        const auto frame = BuildFrame(uint16_t{1}, std::vector<byte>(20'000), kLimit);
        ASSERT_EQ(FeedInChunks(buffer, frame, 4096), 1);
        const auto kept = buffer.Capacity();
        EXPECT_GT(kept, 20'000u);
        EXPECT_LE(kept, 64u * 1024);
        ASSERT_EQ(FeedInChunks(buffer, frame, 4096), 1);
        EXPECT_EQ(buffer.Capacity(), kept) << "같은 크기 프레임에 다시 잡지 않는다";
    }

    // 다 비지 않았으면(다음 프레임 조각이 남음) 큰 버퍼라도 놓지 않고 남은 바이트를 지킨다.
    TEST(PacketBufferTest, KeepsPartialNextFrameAfterALargeFrame)
    {
        PacketBuffer buffer(kLimit);
        auto stream = BuildFrame(uint16_t{1}, std::vector<byte>(200'000), kLimit);
        const auto next = BuildFrame(uint16_t{2}, Bytes("next"), kLimit);
        stream.insert(stream.end(), next.begin(), next.begin() + 3);
        ASSERT_EQ(FeedInChunks(buffer, stream, 4096), 1);
        EXPECT_GT(buffer.Capacity(), 64u * 1024) << "남은 바이트가 있으면 놓지 않는다";

        buffer.Append(std::span(next).subspan(3));
        PacketHeader header{};
        std::vector<byte> payload;
        ASSERT_TRUE(buffer.TryExtract(header, payload));
        const uint16_t id = header.id;   // pack(1) 필드라 값으로 꺼내 비교한다
        EXPECT_EQ(id, 2);
        EXPECT_EQ(payload, Bytes("next"));
        EXPECT_EQ(buffer.Capacity(), 0u) << "그 뒤 다 비면 놓는다";
    }

    // 오래 쓰면서 앞부분을 당겨 오는(Compact) 경로를 많이 지나도 내용이 깨지지 않는다.
    TEST(PacketBufferTest, LongRunWithPartialFramesStaysConsistent)
    {
        PacketBuffer buffer(kLimit);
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
                const auto frame = BuildFrame(uint16_t{9}, body, kLimit);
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
