#include <gtest/gtest.h>

#include "Server/Core/Src/Packet/PacketDispatcher.h"
#include "Server/Core/Src/Packet/OwnerIdTable.h"

namespace
{
    using Core::PacketDispatcher;
    using Core::OwnerIdTable;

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
        dispatcher.Register(ETestPacket::Move, [&](const Context& context, const std::span<const byte> payload) {
            seenSession = context.sessionId;
            seenBytes = payload.size();
        });

        const std::array<byte, 8> payload{};
        dispatcher.Dispatch(ETestPacket::Move, Context{7}, payload);

        EXPECT_EQ(seenSession, 7);
        EXPECT_EQ(seenBytes, 8u);
        EXPECT_TRUE(dispatcher.HasHandler(ETestPacket::Move));
        EXPECT_FALSE(dispatcher.HasHandler(ETestPacket::Chat));
    }

    TEST(DispatcherTest, UnknownPacketIsIgnored)
    {
        PacketDispatcher<ETestPacket, Context> dispatcher;
        bool called = false;
        dispatcher.Register(ETestPacket::Move, [&](const Context&, std::span<const byte>) { called = true; });
        dispatcher.Dispatch(ETestPacket::Unknown, Context{}, {});
        EXPECT_FALSE(called);
    }

    class Handler
    {
    public:
        void OnChat(const Context& context, const std::span<const byte> payload)
        {
            lastSession = context.sessionId;
            lastBytes = payload.size();
        }
        int32_t lastSession{};
        size_t lastBytes{};
    };

    TEST(DispatcherTest, MemberFunctionHandler)
    {
        PacketDispatcher<ETestPacket, Context> dispatcher;
        Handler handler;
        dispatcher.Register(ETestPacket::Chat, &handler, &Handler::OnChat);

        const std::array<byte, 3> payload{};
        dispatcher.Dispatch(ETestPacket::Chat, Context{11}, payload);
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

    // I/O 스레드가 페이로드 앞부분만 보고 주인(레인을 고를 키)을 뽑는다.
    TEST(OwnerIdTableTest, PeeksOwnerAtRegisteredOffset)
    {
        OwnerIdTable<ETestPacket> table;
        table.Register<uint64_t>(ETestPacket::Move);
        table.Register<uint32_t>(ETestPacket::Chat, 2);

        std::array<byte, 12> payload{};
        const uint64_t sessionId = 0x1122334455667788;
        std::memcpy(payload.data(), &sessionId, sizeof(sessionId));
        EXPECT_EQ(table.Find(ETestPacket::Move, payload), sessionId);

        const uint32_t zoneId = 0xABCD;
        std::memcpy(payload.data() + 2, &zoneId, sizeof(zoneId));
        EXPECT_EQ(table.Find(ETestPacket::Chat, payload), zoneId);
    }

    TEST(OwnerIdTableTest, ShortPayloadOrUnknownPacketGivesNothing)
    {
        OwnerIdTable<ETestPacket> table;
        table.Register<uint64_t>(ETestPacket::Move, 4);

        const std::array<byte, 11> tooShort{};  // offset 4 + 8 = 12 필요
        EXPECT_FALSE(table.Find(ETestPacket::Move, tooShort).has_value());
        const std::array<byte, 12> exact{};
        EXPECT_TRUE(table.Find(ETestPacket::Move, exact).has_value());
        EXPECT_FALSE(table.Find(ETestPacket::Chat, exact).has_value());
    }
}
