#include <gtest/gtest.h>

#include "App/GatewayConfig.h"
#include "Server/Common/Src/ContentLimit.h"
#include "Server/Common/Src/Packet/RelayEnvelope.h"

namespace
{
    class GatewayConfigTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            const auto* const info = ::testing::UnitTest::GetInstance()->current_test_info();
            _path = std::filesystem::temp_directory_path() /
                    std::format("game-servers-gateway-{}-{}.cfg", info->name(), ::GetCurrentProcessId());
        }

        void TearDown() override
        {
            std::error_code error;
            std::filesystem::remove(_path, error);
        }

        [[nodiscard]] GatewayConfig Load(const std::string_view text) const
        {
            std::ofstream(_path, std::ios::binary) << text;
            return LoadConfig(_path.string());
        }

        [[nodiscard]] static std::string Body(const int64_t client, const int64_t body)
        {
            return std::format("packet.max_client_body_bytes = {}\npacket.max_body_bytes = {}\n", client, body);
        }

        std::filesystem::path _path;
    };

    constexpr auto kClientMin = static_cast<int64_t>(Common::kMaxClientSendBodyBytes);
    constexpr auto kBodyMin = static_cast<int64_t>(Common::kMaxFrameBodyBytes);
    constexpr auto kMax = Common::kMaxConfigBodyBytes;
    // 클라이언트 패킷 길에서 가장 큰 봉투: World 가 릴레이 봉투(10)를 벗기고 Zone 으로 사람 단위 봉투(18)로 다시 싼다.
    constexpr auto kEnvelope = static_cast<int64_t>(Common::kPlayerStreamEnvelopeBytes);
    constexpr auto kRelayEnvelope = static_cast<int64_t>(Common::kRelayEnvelopeBytes);

    TEST_F(GatewayConfigTest, MissingKeysUseTheLimitConstants)
    {
        const auto config = Load("client_port = 9000\n");
        EXPECT_EQ(config.maxClientBodyBytes, Common::kMaxClientSendBodyBytes);
        EXPECT_EQ(config.maxBodyBytes, Common::kMaxFrameBodyBytes);
    }

    TEST_F(GatewayConfigTest, BodyLimitsAcceptTheirMinimumAndMaximum)
    {
        const auto atMin = Load(Body(kClientMin, kBodyMin));
        EXPECT_EQ(atMin.maxClientBodyBytes, static_cast<uint32_t>(kClientMin));
        EXPECT_EQ(atMin.maxBodyBytes, static_cast<uint32_t>(kBodyMin));

        const auto atMax = Load(Body(kMax - kEnvelope, kMax));
        EXPECT_EQ(atMax.maxClientBodyBytes, static_cast<uint32_t>(kMax - kEnvelope));
        EXPECT_EQ(atMax.maxBodyBytes, static_cast<uint32_t>(kMax));
    }

    TEST_F(GatewayConfigTest, BodyLimitsOutsideTheirRangeStopStartup)
    {
        EXPECT_THROW(static_cast<void>(Load(Body(kClientMin - 1, kBodyMin))), std::exception) << "클라이언트 상한이 상수보다 작다";
        EXPECT_THROW(static_cast<void>(Load(Body(kClientMin, kBodyMin - 1))), std::exception) << "본문 상한이 상수보다 작다";
        EXPECT_THROW(static_cast<void>(Load(Body(kClientMin, kMax + 1))), std::exception) << "본문 상한이 64MB 를 넘는다";
        EXPECT_THROW(static_cast<void>(Load(Body(kMax + 1, kMax))), std::exception) << "클라이언트 상한이 64MB 를 넘는다";
    }

    // 문구로 어느 검사가 멈췄는지 본다: 본문 상한도 관계가 맞게 올려 두므로, 클라이언트 상한의 범위 검사가 없어지면
    // 다음 키(max_body_bytes)의 범위 검사가 먼저 던져 문구가 달라진다.
    TEST_F(GatewayConfigTest, ClientLimitAboveMaximumIsStoppedByItsOwnRangeCheck)
    {
        try
        {
            static_cast<void>(Load(Body(kMax + 1, kMax + 1 + kEnvelope)));
            FAIL() << "클라이언트 상한이 64MB 를 넘는데 기동했다";
        }
        catch (const std::exception& ex)
        {
            const std::string_view message = ex.what();
            EXPECT_NE(message.find("'packet.max_client_body_bytes' 의 값이 범위를 벗어났다"), std::string_view::npos) << message;
        }
    }

    // 막는 것: max_client_body_bytes + 18(World -> Zone 봉투) > max_body_bytes 면 받아 놓고 넘기지 못하는 패킷이 생긴다.
    TEST_F(GatewayConfigTest, ClientLimitMustFitInTheWorldLinkWithTheRelayEnvelope)
    {
        EXPECT_THROW(static_cast<void>(Load(Body(2 * kBodyMin, kBodyMin))), std::exception) << "클라이언트 상한이 본문 상한보다 크다";
        EXPECT_THROW(static_cast<void>(Load(Body(kBodyMin, kBodyMin))), std::exception) << "같으면 봉투가 넘친다";
        EXPECT_THROW(static_cast<void>(Load(Body(kBodyMin - kRelayEnvelope, kBodyMin))), std::exception)
            << "릴레이 봉투(10)까지만 맞으면 World -> Zone 사람 단위 봉투(18)에서 8바이트 넘친다";
        EXPECT_THROW(static_cast<void>(Load(Body(kBodyMin - kEnvelope + 1, kBodyMin))), std::exception) << "사람 단위 봉투까지 1바이트 넘친다";

        const auto fits = Load(Body(kBodyMin - kEnvelope, kBodyMin));
        EXPECT_EQ(fits.maxClientBodyBytes, static_cast<uint32_t>(kBodyMin - kEnvelope)) << "봉투까지 꼭 맞으면 받는다";
    }

    // 막는 것: 받기에 본문 상한을 넣으면 클라이언트가 1MB 를 보낼 수 있다.
    TEST(GatewayLimitsTest, ClientPortReceivesClientLimitAndSendsBodyLimit)
    {
        const GatewayConfig defaults{};
        const auto limits = ClientPortLimits(defaults);
        EXPECT_EQ(limits.maxReceiveBody, Common::kMaxClientSendBodyBytes);
        EXPECT_EQ(limits.maxSendBody, Common::kMaxFrameBodyBytes);

        const auto configured = ClientPortLimits(GatewayConfig{.maxClientBodyBytes = 70'000, .maxBodyBytes = 2'000'000});
        EXPECT_EQ(configured.maxReceiveBody, 70'000u);
        EXPECT_EQ(configured.maxSendBody, 2'000'000u);
    }

    TEST(GatewayLimitsTest, WorldLinkUsesBodyLimitBothWays)
    {
        const GatewayConfig defaults{};
        const auto limits = WorldLinkLimits(defaults);
        EXPECT_EQ(limits.maxReceiveBody, Common::kMaxFrameBodyBytes);
        EXPECT_EQ(limits.maxSendBody, Common::kMaxFrameBodyBytes);

        const auto configured = WorldLinkLimits(GatewayConfig{.maxClientBodyBytes = 70'000, .maxBodyBytes = 2'000'000});
        EXPECT_EQ(configured.maxReceiveBody, 2'000'000u);
        EXPECT_EQ(configured.maxSendBody, 2'000'000u);
    }

    // 로그인을 못 보낸 클라이언트도 첫 ping(접속 + 로비 주기)은 시한 안에 닿아야 한다. 수백 ms 면 정상 클라이언트가 로그인 전에 끊긴다.
    TEST_F(GatewayConfigTest, LoginTimeoutIsZeroOrAtLeastOneLobbyPingPlusASecond)
    {
        constexpr int64_t kMinTimeoutMs = Common::kLobbyPingIntervalMs + 1000;
        static_assert(kMinLoginTimeout.count() == kMinTimeoutMs, "최소는 로비 ping 주기 + 1초");
        EXPECT_GE(GatewayConfig{}.loginTimeout, kMinLoginTimeout) << "기본값도 최소 이상";

        EXPECT_EQ(Load(std::format("client.login_timeout_ms = {}\n", kMinTimeoutMs)).loginTimeout,
                  std::chrono::milliseconds{kMinTimeoutMs});
        EXPECT_EQ(Load("client.login_timeout_ms = 0\n").loginTimeout, std::chrono::milliseconds::zero()) << "0 = 끈다";

        EXPECT_THROW(static_cast<void>(Load(std::format("client.login_timeout_ms = {}\n", kMinTimeoutMs - 1))), std::exception)
            << "최소보다 1ms 짧다";
        EXPECT_THROW(static_cast<void>(Load("client.login_timeout_ms = 300\n")), std::exception) << "수백 ms 는 로비 ping 주기보다 짧다";
    }

    // 끈 설정이면 검사 타이머를 걸지 않으므로 주기는 보지 않는다.
    TEST_F(GatewayConfigTest, LoginCheckIntervalMustNotExceedTheLoginTimeout)
    {
        EXPECT_EQ(Load("client.login_timeout_ms = 5000\nclient.login_check_interval_ms = 5000\n").loginCheckInterval,
                  std::chrono::milliseconds{5000});
        EXPECT_THROW(static_cast<void>(Load("client.login_timeout_ms = 5000\nclient.login_check_interval_ms = 5001\n")),
                     std::exception);
        EXPECT_EQ(Load("client.login_timeout_ms = 0\nclient.login_check_interval_ms = 60000\n").loginCheckInterval,
                  std::chrono::milliseconds{60000}) << "끈 설정이면 주기는 보지 않는다";
    }

    TEST_F(GatewayConfigTest, LoadedConfigFlowsIntoPortLimits)
    {
        const auto config = Load(Body(100'000, 3'000'000));
        EXPECT_EQ(ClientPortLimits(config).maxReceiveBody, 100'000u);
        EXPECT_EQ(ClientPortLimits(config).maxSendBody, 3'000'000u);
        EXPECT_EQ(WorldLinkLimits(config).maxReceiveBody, 3'000'000u);
        EXPECT_EQ(WorldLinkLimits(config).maxSendBody, 3'000'000u);
    }
}
