#include <gtest/gtest.h>

#include "Server/Core/Src/Packet/PacketDispatcher.h"
#include "Server/Core/Src/Packet/OwnerIdPeek.h"

namespace
{
    using Core::PacketDispatcher;

    enum class ETestPacket : uint16_t
    {
        Move = 1,
        Chat = 2,
        Unknown = 99,
    };

    struct Context
    {
        int32_t sessionId{};
    };

    TEST(DispatcherTest, CallsRegisteredHandlerWithContextAndPayload)
    {
        PacketDispatcher<ETestPacket, Context> dispatcher;
        int32_t seenSession = 0;
        size_t seenBytes = 0;
        dispatcher.Register(ETestPacket::Move, [&](const Context& context, const std::span<const byte> payloadBytes) {
            seenSession = context.sessionId;
            seenBytes = payloadBytes.size();
        });

        const std::array<byte, 8> payloadBytes{};
        dispatcher.Dispatch(ETestPacket::Move, Context{7}, payloadBytes);

        EXPECT_EQ(seenSession, 7);
        EXPECT_EQ(seenBytes, 8u);
        EXPECT_TRUE(dispatcher.HasHandler(ETestPacket::Move));
        EXPECT_FALSE(dispatcher.HasHandler(ETestPacket::Chat));
    }

    TEST(DispatcherTest, UnknownPacketIsIgnored)
    {
        PacketDispatcher<ETestPacket, Context> dispatcher;
        bool isCalled = false;
        dispatcher.Register(ETestPacket::Move, [&](const Context&, std::span<const byte>) { isCalled = true; });
        dispatcher.Dispatch(ETestPacket::Unknown, Context{}, {});
        EXPECT_FALSE(isCalled);
    }

    struct Handler
    {
        void OnChat(const Context& context, const std::span<const byte> payloadBytes)
        {
            lastSession = context.sessionId;
            lastBytes = payloadBytes.size();
        }
        int32_t lastSession{};
        size_t lastBytes{};
    };

    TEST(DispatcherTest, MemberFunctionHandler)
    {
        PacketDispatcher<ETestPacket, Context> dispatcher;
        Handler handler;
        dispatcher.Register(ETestPacket::Chat, &handler, &Handler::OnChat);

        const std::array<byte, 3> payloadBytes{};
        dispatcher.Dispatch(ETestPacket::Chat, Context{11}, payloadBytes);
        EXPECT_EQ(handler.lastSession, 11);
        EXPECT_EQ(handler.lastBytes, 3u);
    }

    TEST(DispatcherTest, ReRegisterReplacesHandler)
    {
        PacketDispatcher<ETestPacket, Context> dispatcher;
        int32_t which = 0;
        dispatcher.Register(ETestPacket::Move, [&](const Context&, std::span<const byte>) { which = 1; });
        dispatcher.Register(ETestPacket::Move, [&](const Context&, std::span<const byte>) { which = 2; });
        dispatcher.Dispatch(ETestPacket::Move, Context{}, {});
        EXPECT_EQ(which, 2);
    }

    // 복사 횟수를 세어 가져가는(&&) 핸들러에 복사가 없는지 본다.
    struct CopyCounter
    {
        static inline int32_t s_copies = 0;
        CopyCounter() = default;
        CopyCounter(const CopyCounter&) { ++s_copies; }
        CopyCounter(CopyCounter&&) noexcept = default;
        CopyCounter& operator=(const CopyCounter&) { ++s_copies; return *this; }
        CopyCounter& operator=(CopyCounter&&) noexcept = default;
    };

    struct ItemsPacket
    {
        static constexpr ETestPacket kPacketId = ETestPacket::Chat;
        std::vector<int32_t> items;
        CopyCounter counter;
    };

    // 디스패처가 ADL 로 찾는다.
    [[nodiscard]] bool TryFromBytes(ItemsPacket& packet, const std::span<const byte> payloadBytes)
    {
        if (payloadBytes.empty() || payloadBytes.size() < 1u + std::to_integer<size_t>(payloadBytes[0]))
        {
            return false;
        }
        for (const auto value : payloadBytes.subspan(1, std::to_integer<size_t>(payloadBytes[0])))
        {
            packet.items.push_back(std::to_integer<int32_t>(value));
        }
        return true;
    }

    struct ItemsHandler
    {
        void OnTake(const Context&, ItemsPacket&& packet)
        {
            takenItems = std::move(packet.items);
            counter = std::move(packet.counter);
        }
        void OnRead(const Context&, const ItemsPacket& packet) { readItems = packet.items; }

        std::vector<int32_t> takenItems;
        std::vector<int32_t> readItems;
        CopyCounter counter;
    };

    TEST(DispatcherTest, TakingHandlerReceivesThePacketWithoutCopying)
    {
        PacketDispatcher<ETestPacket, Context> dispatcher;
        ItemsHandler handler;
        dispatcher.Register(&handler, &ItemsHandler::OnTake);

        const std::array<byte, 4> payloadBytes{byte{3}, byte{10}, byte{20}, byte{30}};
        CopyCounter::s_copies = 0;
        dispatcher.Dispatch(ETestPacket::Chat, Context{}, payloadBytes);

        EXPECT_EQ(handler.takenItems, (std::vector<int32_t>{10, 20, 30}));
        EXPECT_EQ(CopyCounter::s_copies, 0) << "해석한 패킷을 핸들러로 옮긴다";
    }

    TEST(DispatcherTest, ParsedHandlersSkipMalformedPayload)
    {
        PacketDispatcher<ETestPacket, Context> dispatcher;
        ItemsHandler handler;
        dispatcher.Register(&handler, &ItemsHandler::OnRead);

        const std::array<byte, 2> shortPayloadBytes{byte{3}, byte{10}};
        dispatcher.Dispatch(ETestPacket::Chat, Context{}, shortPayloadBytes);
        EXPECT_TRUE(handler.readItems.empty()) << "형식이 깨지면 핸들러를 부르지 않는다";

        const std::array<byte, 2> payloadBytes{byte{1}, byte{7}};
        dispatcher.Dispatch(ETestPacket::Chat, Context{}, payloadBytes);
        EXPECT_EQ(handler.readItems, (std::vector<int32_t>{7}));
    }

    TEST(OwnerIdPeekTest, PeeksOwnerAtOffset)
    {
        std::array<byte, 12> payloadBytes{};
        const uint64_t sessionId = 0x1122334455667788;
        std::memcpy(payloadBytes.data(), &sessionId, sizeof(sessionId));
        EXPECT_EQ(Core::PeekOwnerId<uint64_t>(payloadBytes), sessionId);

        const uint32_t zoneId = 0xABCD;
        std::memcpy(payloadBytes.data() + 2, &zoneId, sizeof(zoneId));
        EXPECT_EQ(Core::PeekOwnerId<uint32_t>(payloadBytes, 2), zoneId);
    }

    TEST(OwnerIdPeekTest, ShortPayloadGivesNothing)
    {
        // offset 4 + 8 = 12 필요
        const std::array<byte, 11> tooShortBytes{};
        EXPECT_FALSE(Core::PeekOwnerId<uint64_t>(tooShortBytes, 4).has_value());
        const std::array<byte, 12> exactBytes{};
        EXPECT_TRUE(Core::PeekOwnerId<uint64_t>(exactBytes, 4).has_value());
    }
}
