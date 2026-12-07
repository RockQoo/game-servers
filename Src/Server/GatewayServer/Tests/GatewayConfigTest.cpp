#include <gtest/gtest.h>

#include "App/GatewayConfig.h"
#include "Server/Common/Src/ContentLimit.h"
#include "Server/Common/Src/Packet/RelayEnvelope.h"

namespace
{
    // 테스트마다 임시 폴더에 gateway.cfg 하나를 쓰고 끝나면 지운다(BaseTests ConfigFileTest 와 같은 모양).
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
    // 클라이언트 패킷이 지나는 길에서 가장 큰 봉투: Gateway -> World 릴레이 봉투(10)를 벗긴 뒤 World -> Zone 사람 단위 봉투(18)로 다시 싼다.
    constexpr auto kEnvelope = static_cast<int64_t>(Common::kPlayerStreamEnvelopeBytes);
    constexpr auto kRelayEnvelope = static_cast<int64_t>(Common::kRelayEnvelopeBytes);

    // 키가 없으면 limit.yml 상수(64KB·1MB) 그대로다.
    TEST_F(GatewayConfigTest, MissingKeysUseTheLimitConstants)
    {
        const auto config = Load("client_port = 9000\n");
        EXPECT_EQ(config.maxClientBodyBytes, Common::kMaxClientSendBodyBytes);
        EXPECT_EQ(config.maxBodyBytes, Common::kMaxFrameBodyBytes);
    }

    // 최소(limit.yml 상수)와 최대(64MB)는 받고, 그 밖은 기동을 멈춘다.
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

    // 클라이언트 상한의 최대(64MB) 범위 검사가 관계 검사에 가려지지 않고 실제로 걸리는지: 본문 상한도 같이 올려(관계는 맞게) 넣고,
    // 예외 문구로 어느 검사가 멈췄는지 본다. 범위 검사가 없어지면 다음 키(max_body_bytes)의 범위 검사가 먼저 던져 문구가 달라진다. 재리뷰 C1-05.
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

    // 클라이언트에게 받은 본문은 릴레이 봉투(10바이트)를 씌워 World 링크(보내기 상한 max_body_bytes)로 넘기고, World 는 그것을
    // 사람 단위 봉투(18바이트)로 다시 싸 Zone 으로 넘긴다(짝 서버는 같은 max_body_bytes). 그래서 max_client_body_bytes + 18 > max_body_bytes 면
    // 받아 놓고 넘기지 못하는 패킷이 생긴다 -- 기동 때 멈춘다. 리뷰 C1-04, 재리뷰 C1-01 재현.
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

    // 클라이언트 포트는 받기만 클라이언트 상한(64KB), 보내기는 본문 상한(1MB). 받기에 본문 상한을 넣으면 클라이언트가 1MB 를 보낼 수 있다. 리뷰 C1-05.
    TEST(GatewayLimitsTest, ClientPortReceivesClientLimitAndSendsBodyLimit)
    {
        const GatewayConfig defaults{};
        const auto limits = ClientPortLimits(defaults);
        EXPECT_EQ(limits.maxReceiveBody, Common::kMaxClientSendBodyBytes);
        EXPECT_EQ(limits.maxSendBody, Common::kMaxFrameBodyBytes);

        // 설정값이 그대로 간다(두 값이 바뀌어 들어가지 않는다)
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

    // 설정 파일 → 상한까지 한 번에: 기본 gateway.cfg 값이면 클라이언트 포트 받기 64KB, 나머지 1MB.
    TEST_F(GatewayConfigTest, LoadedConfigFlowsIntoPortLimits)
    {
        const auto config = Load(Body(100'000, 3'000'000));
        EXPECT_EQ(ClientPortLimits(config).maxReceiveBody, 100'000u);
        EXPECT_EQ(ClientPortLimits(config).maxSendBody, 3'000'000u);
        EXPECT_EQ(WorldLinkLimits(config).maxReceiveBody, 3'000'000u);
        EXPECT_EQ(WorldLinkLimits(config).maxSendBody, 3'000'000u);
    }
}
