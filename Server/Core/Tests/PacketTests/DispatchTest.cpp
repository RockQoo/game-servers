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

    // 해석된 구조체를 받는 핸들러. 복사 횟수를 세는 멤버로 "가져가는(&&) 핸들러는 복사가 없다"를 본다.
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

    // 디스패처가 ADL 로 찾는다. 첫 바이트가 개수, 그 뒤가 값(바이트 하나씩). 모자라면 실패.
    [[nodiscard]] bool FromBytes(ItemsPacket& packet, const std::span<const byte> payload)
    {
        if (payload.empty() || payload.size() < 1u + std::to_integer<size_t>(payload[0]))
        {
            return false;
        }
        for (const auto value : payload.subspan(1, std::to_integer<size_t>(payload[0])))
        {
            packet.items.push_back(std::to_integer<int32_t>(value));
        }
        return true;
    }

    class ItemsHandler
    {
    public:
        void OnTake(const Context&, ItemsPacket&& packet)
        {
            taken = std::move(packet.items);
            counter = std::move(packet.counter);
        }
        void OnRead(const Context&, const ItemsPacket& packet) { read = packet.items; }

        std::vector<int32_t> taken;
        std::vector<int32_t> read;
        CopyCounter counter;
    };

    TEST(DispatcherTest, TakingHandlerReceivesThePacketWithoutCopying)
    {
        PacketDispatcher<ETestPacket, Context> dispatcher;
        ItemsHandler handler;
        dispatcher.Register(&handler, &ItemsHandler::OnTake);

        const std::array<byte, 4> payload{byte{3}, byte{10}, byte{20}, byte{30}};
        CopyCounter::s_copies = 0;
        dispatcher.Dispatch(ETestPacket::Chat, Context{}, payload);

        EXPECT_EQ(handler.taken, (std::vector<int32_t>{10, 20, 30}));
        EXPECT_EQ(CopyCounter::s_copies, 0) << "해석한 패킷을 핸들러로 옮긴다";
    }

    TEST(DispatcherTest, ParsedHandlersSkipMalformedPayload)
    {
        PacketDispatcher<ETestPacket, Context> dispatcher;
        ItemsHandler handler;
        dispatcher.Register(&handler, &ItemsHandler::OnRead);

        const std::array<byte, 2> shortPayload{byte{3}, byte{10}};
        dispatcher.Dispatch(ETestPacket::Chat, Context{}, shortPayload);
        EXPECT_TRUE(handler.read.empty()) << "형식이 깨지면 핸들러를 부르지 않는다";

        const std::array<byte, 2> payload{byte{1}, byte{7}};
        dispatcher.Dispatch(ETestPacket::Chat, Context{}, payload);
        EXPECT_EQ(handler.read, (std::vector<int32_t>{7}));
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
