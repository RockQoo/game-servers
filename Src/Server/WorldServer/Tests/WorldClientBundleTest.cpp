#include "WorldFlowHarness.h"

#include "App/WorldPerf.h"

#include "Server/Common/Src/Packet/RelayEnvelope.h"

// 존이 보낸 클라이언트행 묶음(Z2WClientBundle)을 World 가 풀지 않고 그 Gateway 에만 넘기는지, 낱개 Z2WRelay 와 섞여도 존이 보낸 순서대로인지.
namespace
{
    using namespace WorldFlow;

    constexpr Core::SessionId kClient = 21;
    constexpr Core::SessionId kOtherClient = 22;
    constexpr PlayerId kPlayer{4'100'000'000'000'000'201};

    [[nodiscard]] std::vector<byte> Z2WBundle(const uint64_t gatewayLinkId, const Core::SessionId clientSessionId, const uint16_t innerPacketId)
    {
        Common::ClientBundleFrame bundle{gatewayLinkId};
        const std::array inner{byte{1}, byte{2}, byte{3}};
        bundle.Add(clientSessionId, innerPacketId, inner);
        std::vector<byte> frame;
        bundle.MoveTo(frame);
        return {frame.begin() + Core::PacketHeader::HeaderSize(), frame.end()};
    }

    [[nodiscard]] std::string PerfLine()
    {
        // [Perf] 줄은 Info 인데 테스트 main 은 경고 이상만 남긴다.
        Core::Logger::Instance().Initialize({}, Core::ELogLevel::Info);
        testing::internal::CaptureStdout();
        WorldPerf::Instance().LogAndReset();
        auto line = testing::internal::GetCapturedStdout();
        Core::Logger::Instance().Initialize({}, Core::ELogLevel::Warning);
        return line;
    }

    [[nodiscard]] std::vector<byte> WithoutLink(const std::vector<byte>& z2w)
    {
        return {z2w.begin() + Common::kClientBundleLinkBytes, z2w.end()};
    }

    TEST_F(WorldFlowTest, EnterZoneCarriesTheGatewayLinkOfThatClient)
    {
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kClient, kPlayer, "bundle_enter", 0));

        const auto enters = Only(TakeZoneStream(_zone1), PacketId::W2ZEnterZone);
        ASSERT_EQ(enters.size(), 1u);
        EXPECT_EQ(enters[0].As<Common::W2ZEnterZone>().gatewayLinkId, static_cast<uint64_t>(_gateway->Id()));
    }

    TEST_F(WorldFlowTest, BundleGoesOnlyToItsGatewayWithoutTheLinkHead)
    {
        const auto other = _tap.Make();
        ClientConnects(kClient);
        const auto connect = Common::WrapRelay(kOtherClient, static_cast<uint16_t>(PacketId::G2WClientConnected), {});
        _gatewayHandler.OnPacket(other, Core::PacketHeader{.bodySize = static_cast<uint32_t>(connect.size()),
                                                           .id = static_cast<uint16_t>(PacketId::G2WRelay)}, connect);
        ASSERT_NO_FATAL_FAILURE(Pump());
        (void)_tap.Take(_gateway);
        (void)_tap.Take(other);

        const auto toFirst = Z2WBundle(_gateway->Id(), kClient, 1001);
        const auto toOther = Z2WBundle(other->Id(), kOtherClient, 1002);
        ZoneSends(_zone1, PacketId::Z2WClientBundle, toFirst);
        ZoneSends(_zone1, PacketId::Z2WClientBundle, toOther);
        ZoneSends(_zone1, PacketId::Z2WClientBundle, Z2WBundle(987'654, kClient, 1003));
        ASSERT_NO_FATAL_FAILURE(Pump());

        const auto first = _tap.Take(_gateway);
        ASSERT_EQ(first.size(), 1u) << "모르는 Gateway 몫은 버린다";
        EXPECT_EQ(first[0].packetId, PacketId::W2GClientBundle);
        EXPECT_EQ(first[0].payload, WithoutLink(toFirst));

        const auto second = _tap.Take(other);
        ASSERT_EQ(second.size(), 1u);
        EXPECT_EQ(second[0].packetId, PacketId::W2GClientBundle);
        EXPECT_EQ(second[0].payload, WithoutLink(toOther));
    }

    TEST_F(WorldFlowTest, BundleForAClosedGatewayLinkIsDropped)
    {
        ClientConnects(kClient);
        ASSERT_NO_FATAL_FAILURE(Pump());
        const auto gatewayId = _gateway->Id();
        GatewayLinkCloses();
        ASSERT_NO_FATAL_FAILURE(Pump());
        (void)_tap.Take(_gateway);

        ZoneSends(_zone1, PacketId::Z2WClientBundle, Z2WBundle(gatewayId, kClient, 1001));
        ASSERT_NO_FATAL_FAILURE(Pump());
        EXPECT_TRUE(_tap.Take(_gateway).empty());
    }

    // 버린 묶음은 [Perf] 에 세고, 로그는 몰려와도 초당 한 줄만 남긴다.
    TEST_F(WorldFlowTest, DroppedBundlesAreCountedAndLoggedOncePerSecond)
    {
        auto& perf = WorldPerf::Instance();
        perf.SetEnabled(true);
        (void)PerfLine();

        testing::internal::CaptureStdout();
        for (int index = 0; index < 3; ++index)
        {
            ZoneSends(_zone1, PacketId::Z2WClientBundle, Z2WBundle(987'654, kClient, 1001));
        }
        ASSERT_NO_FATAL_FAILURE(Pump());
        const auto log = testing::internal::GetCapturedStdout();
        size_t lines = 0;
        for (size_t at = log.find("모르는 Gateway 링크의 묶음"); at != std::string::npos; at = log.find("모르는 Gateway 링크의 묶음", at + 1))
        {
            ++lines;
        }
        EXPECT_EQ(lines, 1u) << log;
        EXPECT_NE(log.find("987654"), std::string::npos) << log;

        const auto line = PerfLine();
        perf.SetEnabled(false);
        EXPECT_NE(line.find("DroppedBundles : 3,"), std::string::npos) << line;
        EXPECT_NE(line.find("DroppedRecords : 3,"), std::string::npos) << line;
    }

    // 입장 통지는 낱개 Z2WRelay(BASIC), 그 뒤 출현은 묶음(BROADCAST)으로 같은 링크에 온다. 둘이 World 의 다른 레인을 타면
    // 묶음이 입장 통지를 앞질러 클라이언트가 출현을 지운다. 레인을 막아 두고 셋을 줄 세워 앞지르기가 일어날 자리를 만든다.
    TEST_F(WorldFlowTest, RelayAndBundleLeaveInTheOrderTheZoneSentThem)
    {
        ASSERT_NO_FATAL_FAILURE(ConnectAndLogin(kClient, kPlayer, "bundle_order", 0));
        (void)TakeGateway();
        (void)_tap.Take(_gateway);

        const std::array inner{byte{9}};
        {
            auto hold = HoldBasic();
            ZoneSends(_zone1, PacketId::Z2WRelay, Common::WrapRelay(kClient, 1001, inner));
            ZoneSends(_zone1, PacketId::Z2WClientBundle, Z2WBundle(_gateway->Id(), kClient, 1002));
            ZoneSends(_zone1, PacketId::Z2WRelay, Common::WrapRelay(kClient, 1003, inner));
        }
        ASSERT_NO_FATAL_FAILURE(Pump());

        const auto frames = _tap.Take(_gateway);
        ASSERT_EQ(frames.size(), 3u);
        EXPECT_EQ(frames[0].packetId, PacketId::W2GRelay);
        EXPECT_EQ(frames[1].packetId, PacketId::W2GClientBundle);
        EXPECT_EQ(frames[2].packetId, PacketId::W2GRelay);
        const auto last = Common::UnwrapRelay(frames[2].payload);
        ASSERT_TRUE(last.has_value());
        EXPECT_EQ(last->envelope.innerPacketId, 1003);
    }
}
