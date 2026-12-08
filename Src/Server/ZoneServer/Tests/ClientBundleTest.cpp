#include <gtest/gtest.h>

#include <map>

#include "Processor/ClientBundler.h"

#include "Server/Common/Src/ContentLimit.h"
#include "Server/Common/Src/Packet/RelayEnvelope.h"
#include "Server/Core/Src/Packet/PacketFramer.h"

// 클라이언트행 묶음: 존(ClientBundler) -> World(앞 8바이트 빼고 넘김) -> Gateway(ForEachClientBundleRecord) 를 소켓 없이 잇는다.
namespace
{
    using namespace Common;

    struct Frame
    {
        uint16_t id{};
        std::vector<byte> body;
    };

    [[nodiscard]] std::vector<Frame> SplitFrames(const std::span<const byte> bytes)
    {
        std::vector<Frame> frames;
        size_t at = 0;
        while (at < bytes.size())
        {
            Core::PacketHeader header{};
            EXPECT_GE(bytes.size() - at, Core::PacketHeader::HeaderSize());
            std::memcpy(&header, bytes.data() + at, sizeof(header));
            at += Core::PacketHeader::HeaderSize();
            EXPECT_GE(bytes.size() - at, header.bodySize);
            frames.push_back(Frame{header.id, {bytes.begin() + at, bytes.begin() + at + header.bodySize}});
            at += header.bodySize;
        }
        return frames;
    }

    template <typename... TValues>
    [[nodiscard]] std::vector<byte> Raw(const TValues&... values)
    {
        std::vector<byte> out;
        (out.insert(out.end(), reinterpret_cast<const byte*>(&values), reinterpret_cast<const byte*>(&values) + sizeof(values)), ...);
        return out;
    }

    [[nodiscard]] std::vector<byte> Payload(const size_t size, const uint8_t seed)
    {
        std::vector<byte> payload(size);
        for (size_t i = 0; i < size; ++i)
        {
            payload[i] = static_cast<byte>(seed + i);
        }
        return payload;
    }

    TEST(ClientBundleTest, FrameIsHeaderThenLinkThenCountThenRecords)
    {
        ClientBundleFrame bundle{9};
        const std::array inner{byte{7}, byte{8}};
        bundle.Add(42, 3, inner);
        bundle.Add(43, 4, {});

        std::vector<byte> out;
        bundle.MoveTo(out);
        EXPECT_TRUE(bundle.Empty());

        auto expected = Raw(uint32_t{8 + 4 + 14 + 2 + 14}, static_cast<uint16_t>(PacketId::Z2WClientBundle),
                            uint64_t{9}, uint32_t{2},
                            uint64_t{42}, uint16_t{3}, uint32_t{2});
        expected.insert(expected.end(), inner.begin(), inner.end());
        const auto second = Raw(uint64_t{43}, uint16_t{4}, uint32_t{0});
        expected.insert(expected.end(), second.begin(), second.end());
        EXPECT_EQ(out, expected);
    }

    TEST(ClientBundleTest, MoveToAppendsAfterFramesAlreadyInTheOutbox)
    {
        ClientBundleFrame first{1};
        ClientBundleFrame second{2};
        first.Add(10, 1, Payload(3, 0));
        second.Add(20, 2, Payload(5, 0));

        std::vector<byte> out;
        first.MoveTo(out);
        const auto firstSize = out.size();
        second.MoveTo(out);

        const auto frames = SplitFrames(out);
        ASSERT_EQ(frames.size(), 2u);
        EXPECT_EQ(PeekClientBundleLink(frames[0].body), 1u);
        EXPECT_EQ(PeekClientBundleLink(frames[1].body), 2u);
        EXPECT_EQ(firstSize, Core::PacketHeader::HeaderSize() + frames[0].body.size());

        // 빈 묶음은 아무것도 붙이지 않는다.
        first.MoveTo(out);
        EXPECT_EQ(SplitFrames(out).size(), 2u);
    }

    TEST(ClientBundleTest, RecordsComeBackInOrderAndBrokenBundlesStopThere)
    {
        ClientBundleFrame bundle{5};
        bundle.Add(1, 100, Payload(4, 1));
        bundle.Add(2, 200, Payload(0, 0));
        bundle.Add(1, 300, Payload(9, 2));
        std::vector<byte> out;
        bundle.MoveTo(out);
        const auto w2g = std::span<const byte>(out).subspan(Core::PacketHeader::HeaderSize() + kClientBundleLinkBytes);

        std::vector<std::pair<uint64_t, uint16_t>> seen;
        EXPECT_TRUE(ForEachClientBundleRecord(w2g, [&](const ClientBundleRecord& record)
        {
            seen.emplace_back(record.clientSessionId, record.innerPacketId);
        }));
        EXPECT_EQ(seen, (std::vector<std::pair<uint64_t, uint16_t>>{{1, 100}, {2, 200}, {1, 300}}));

        // 마지막 기록 몸이 한 바이트 모자람: 앞 둘만 넘기고 실패.
        seen.clear();
        EXPECT_FALSE(ForEachClientBundleRecord(w2g.first(w2g.size() - 1), [&](const ClientBundleRecord& record)
        {
            seen.emplace_back(record.clientSessionId, record.innerPacketId);
        }));
        EXPECT_EQ(seen.size(), 2u);

        // 개수보다 바이트가 남음.
        std::vector<byte> trailing(w2g.begin(), w2g.end());
        trailing.push_back(byte{0});
        EXPECT_FALSE(ForEachClientBundleRecord(trailing, [](const ClientBundleRecord&) {}));

        EXPECT_FALSE(ForEachClientBundleRecord(std::span<const byte>{}, [](const ClientBundleRecord&) {}));
        EXPECT_FALSE(PeekClientBundleLink(Raw(uint64_t{1})).has_value()) << "개수 자리까지 없으면 머리가 아니다";
    }

    TEST(ClientBundleTest, BundlerSplitsByGatewayKeepingTheOrderInEach)
    {
        ClientBundler bundler{kMaxFrameBodyBytes};
        std::vector<byte> outbox;
        const std::vector<ClientRoute> first{{1, 11}, {2, 21}, {1, 12}};
        const std::vector<ClientRoute> second{{2, 21}, {1, 11}};
        ASSERT_TRUE(bundler.Add(first, 100, Payload(3, 0), outbox));
        ASSERT_TRUE(bundler.Add(second, 200, Payload(2, 0), outbox));
        EXPECT_TRUE(outbox.empty()) << "상한 전에는 비울 때까지 들고 있다";
        bundler.MoveAllTo(outbox);
        EXPECT_EQ(bundler.HeldBytes(), 0u);

        const auto frames = SplitFrames(outbox);
        ASSERT_EQ(frames.size(), 2u) << "Gateway 하나에 묶음 하나";
        std::map<uint64_t, std::vector<std::pair<uint64_t, uint16_t>>> byGateway;
        for (const auto& frame : frames)
        {
            EXPECT_EQ(frame.id, static_cast<uint16_t>(PacketId::Z2WClientBundle));
            const auto link = PeekClientBundleLink(frame.body);
            ASSERT_TRUE(link.has_value());
            EXPECT_TRUE(ForEachClientBundleRecord(std::span<const byte>(frame.body).subspan(kClientBundleLinkBytes),
                                                  [&](const ClientBundleRecord& record)
            {
                byGateway[*link].emplace_back(record.clientSessionId, record.innerPacketId);
            }));
        }
        EXPECT_EQ(byGateway[1], (std::vector<std::pair<uint64_t, uint16_t>>{{11, 100}, {12, 100}, {11, 200}}));
        EXPECT_EQ(byGateway[2], (std::vector<std::pair<uint64_t, uint16_t>>{{21, 100}, {21, 200}}));
    }

    TEST(ClientBundleTest, BundlerClosesABundleExactlyAtTheLimit)
    {
        constexpr size_t kPayload = 10;
        constexpr uint32_t kMaxBody = kClientBundleLinkBytes + kClientBundleCountBytes + 2 * (kClientBundleRecordHeadBytes + kPayload);
        ClientBundler bundler{kMaxBody};
        std::vector<byte> outbox;
        const std::vector<ClientRoute> three{{7, 1}, {7, 2}, {7, 3}};
        ASSERT_TRUE(bundler.Add(three, 5, Payload(kPayload, 0), outbox));

        auto frames = SplitFrames(outbox);
        ASSERT_EQ(frames.size(), 1u) << "셋째가 안 들어가 앞 둘을 먼저 함에 넘긴다";
        EXPECT_EQ(frames[0].body.size(), kMaxBody) << "상한과 같은 본문은 들어간다";

        bundler.MoveAllTo(outbox);
        frames = SplitFrames(outbox);
        ASSERT_EQ(frames.size(), 2u);
        EXPECT_EQ(frames[1].body.size(), kMaxBody - kClientBundleRecordHeadBytes - kPayload);

        // 한 바이트 더 큰 통지는 혼자서도 상한을 넘는다: 넣지 않고 false.
        const auto before = outbox.size();
        constexpr size_t kTooBig = kMaxBody - kClientBundleLinkBytes - kClientBundleCountBytes - kClientBundleRecordHeadBytes + 1;
        EXPECT_FALSE(bundler.Add(three, 5, Payload(kTooBig, 0), outbox));
        EXPECT_TRUE(bundler.Add(three, 5, Payload(kTooBig - 1, 0), outbox)) << "상한과 같으면 혼자서는 들어간다";
        bundler.MoveAllTo(outbox);
        EXPECT_EQ(SplitFrames(std::span<const byte>(outbox).subspan(before)).size(), 3u) << "기록 하나에 묶음 하나";
    }

    // 끊긴 Gateway(링크 id 가 다시 오지 않음)의 칸은 한동안 기록이 없으면 놓는다. 쓰이는 칸은 남는다.
    TEST(ClientBundleTest, IdleGatewaySlotsAreReleased)
    {
        ClientBundler bundler{kMaxFrameBodyBytes};
        std::vector<byte> outbox;
        for (uint64_t link = 1; link <= 100; ++link)
        {
            ASSERT_TRUE(bundler.Add(std::vector<ClientRoute>{{link, link}}, 5, Payload(4, 0), outbox));
        }
        bundler.MoveAllTo(outbox);
        EXPECT_EQ(bundler.BundleSlotCount(), 100u);

        const std::vector<ClientRoute> live{{7, 70}};
        for (uint32_t flush = 0; flush < ClientBundler::IdleFlushesBeforeRelease(); ++flush)
        {
            ASSERT_TRUE(bundler.Add(live, 5, Payload(4, 0), outbox));
            outbox.clear();
            bundler.MoveAllTo(outbox);
        }
        EXPECT_EQ(bundler.BundleSlotCount(), 1u) << "기록이 계속 오는 링크 7 만 남는다";

        outbox.clear();
        ASSERT_TRUE(bundler.Add(std::vector<ClientRoute>{{3, 30}}, 5, Payload(4, 0), outbox));
        bundler.MoveAllTo(outbox);
        const auto frames = SplitFrames(outbox);
        ASSERT_EQ(frames.size(), 1u) << "놓은 링크도 다시 오면 새 칸으로 보낸다";
        EXPECT_EQ(PeekClientBundleLink(frames[0].body), std::optional<uint64_t>{3});
    }

    // 예전 길(대상마다 Z2WRelay -> World 봉투째 -> Gateway 알맹이만)과 새 길(묶음)에서 클라이언트마다 받는 바이트가 같은가.
    // 상한을 작게 잡아 나누기와 비우기 사이 경계가 여러 번 섞이게 한다.
    TEST(ClientBundleTest, ClientsReceiveTheSameBytesAsTheOldPerTargetRelay)
    {
        constexpr uint32_t kMaxBody = 160;
        const std::map<Core::SessionId, uint64_t> gatewayOf{{1, 100}, {2, 100}, {3, 200}, {4, 200}, {5, 300}, {6, 100}};

        std::map<Core::SessionId, std::vector<byte>> oldBytes;
        std::map<Core::SessionId, std::vector<byte>> newBytes;
        ClientBundler bundler{kMaxBody};
        std::vector<byte> outbox;
        size_t frameCount = 0;
        size_t recordCount = 0;

        const auto deliverNew = [&]
        {
            for (const auto& frame : SplitFrames(outbox))
            {
                ++frameCount;
                EXPECT_EQ(frame.id, static_cast<uint16_t>(PacketId::Z2WClientBundle));
                EXPECT_LE(frame.body.size(), kMaxBody);
                const auto link = PeekClientBundleLink(frame.body);
                ASSERT_TRUE(link.has_value());
                // World 가 하는 일: 앞 8바이트만 빼고 넘긴다.
                const auto w2g = std::span<const byte>(frame.body).subspan(kClientBundleLinkBytes);
                EXPECT_TRUE(ForEachClientBundleRecord(w2g, [&](const ClientBundleRecord& record)
                {
                    ++recordCount;
                    EXPECT_EQ(gatewayOf.at(record.clientSessionId), *link) << "다른 Gateway 의 묶음에 들어갔다";
                    Core::AppendFrame(newBytes[record.clientSessionId], record.innerPacketId, record.innerPayload, kMaxFrameBodyBytes);
                }));
            }
            outbox.clear();
        };

        uint32_t state = 12345;
        const auto next = [&state](const uint32_t bound)
        {
            state = state * 1103515245u + 12345u;
            return (state >> 16) % bound;
        };
        size_t sent = 0;
        for (int round = 0; round < 400; ++round)
        {
            std::vector<ClientRoute> targets;
            for (const auto& [session, gateway] : gatewayOf)
            {
                if (next(2) == 0)
                {
                    targets.push_back(ClientRoute{gateway, session});
                }
            }
            const auto innerId = static_cast<uint16_t>(1000 + next(30));
            const auto payload = Payload(next(60), static_cast<uint8_t>(round));

            for (const auto& target : targets)
            {
                // 예전 길: 대상마다 봉투 + 프레임, World 는 봉투째, Gateway 는 알맹이만 클라이언트에.
                const auto relay = WrapRelay(target.clientSessionId, innerId, payload);
                const auto frame = Core::BuildFrame(PacketId::Z2WRelay, relay, kMaxFrameBodyBytes);
                const auto view = UnwrapRelay(std::span<const byte>(frame).subspan(Core::PacketHeader::HeaderSize()));
                ASSERT_TRUE(view.has_value());
                Core::AppendFrame(oldBytes[target.clientSessionId], view->envelope.innerPacketId, view->innerPayload, kMaxFrameBodyBytes);
            }
            sent += targets.size();

            ASSERT_TRUE(bundler.Add(targets, innerId, payload, outbox));
            if (next(5) == 0)
            {
                bundler.MoveAllTo(outbox);
                deliverNew();
            }
        }
        bundler.MoveAllTo(outbox);
        deliverNew();

        EXPECT_EQ(recordCount, sent);
        EXPECT_LT(frameCount, sent) << "묶여서 프레임이 대상 수보다 적다";
        EXPECT_EQ(newBytes, oldBytes);
    }
}
