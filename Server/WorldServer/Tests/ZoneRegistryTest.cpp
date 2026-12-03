#include <gtest/gtest.h>

#include "World/ZoneRegistry.h"

// 채널 고르기. 존 연결(세션)은 비워 둔다 -- 고르기는 등록된 키와 인원 수만 본다.
namespace
{
    using Common::ChannelId;
    using Common::ZoneId;

    constexpr int32_t kCapacity = 2;

    class ZoneRegistryTest : public ::testing::Test
    {
    protected:
        // 2x2 격자의 두 존을 채널 수만큼 등록한다. 같은 존의 채널들은 같은 사각형이다.
        void Register(const uint32_t zone, const uint16_t channel)
        {
            const float x = static_cast<float>((zone - 1) % 2) * 100.0f;
            const float y = static_cast<float>((zone - 1) / 2) * 100.0f;
            _registry.Add(ZoneKey{ZoneId{zone}, ChannelId{channel}}, nullptr, x, x + 100.0f, y, y + 100.0f);
        }

        void Fill(const uint32_t zone, const uint16_t channel, const int32_t count)
        {
            _registry.AddPopulation(ZoneKey{ZoneId{zone}, ChannelId{channel}}, count);
        }

        [[nodiscard]] std::optional<ChannelId> Pick(const uint32_t zone, const uint16_t preferred) const
        {
            return _registry.PickChannel(ZoneId{zone}, ChannelId{preferred}, kCapacity);
        }

        ZoneRegistry _registry;
    };

    TEST_F(ZoneRegistryTest, PreferredChannelWinsWhileUnderCapacity)
    {
        Register(1, 1);
        Register(1, 2);
        Fill(1, 1, kCapacity - 1);
        EXPECT_EQ(Pick(1, 1), ChannelId{1}) << "한산한 2채널이 있어도 지금 채널에 자리가 있으면 그대로";
        EXPECT_EQ(Pick(1, 2), ChannelId{2});
    }

    TEST_F(ZoneRegistryTest, FullPreferredChannelSpillsToTheQuietestChannel)
    {
        Register(1, 1);
        Register(1, 2);
        Register(1, 3);
        Fill(1, 1, kCapacity);
        Fill(1, 2, 1);
        EXPECT_EQ(Pick(1, 1), ChannelId{3}) << "정원이 찬 1채널 대신 가장 한산한 3채널";
    }

    TEST_F(ZoneRegistryTest, EveryChannelFullStillAdmitsToTheQuietest)
    {
        Register(1, 1);
        Register(1, 2);
        Fill(1, 1, kCapacity + 3);
        Fill(1, 2, kCapacity + 1);
        EXPECT_EQ(Pick(1, 1), ChannelId{2}) << "정원은 넘을 수 있는 기준이라 거절하지 않는다";
    }

    TEST_F(ZoneRegistryTest, TieGoesToTheLowerChannelNumber)
    {
        Register(1, 3);
        Register(1, 2);
        EXPECT_EQ(Pick(1, 9), ChannelId{2}) << "없는 채널을 원하면 가장 한산한 곳, 같으면 번호가 작은 쪽";
    }

    TEST_F(ZoneRegistryTest, ChannelsOfOtherZonesAreNotCandidates)
    {
        Register(1, 1);
        Register(2, 2);
        Fill(1, 1, kCapacity);
        EXPECT_EQ(Pick(1, 1), ChannelId{1}) << "2번 존의 2채널은 1번 존의 후보가 아니다";
        EXPECT_EQ(Pick(3, 1), std::nullopt) << "등록되지 않은 존";
    }

    TEST_F(ZoneRegistryTest, PopulationIsSharedWithFoundCopiesAndIgnoresUnknownKeys)
    {
        Register(1, 1);
        const auto found = _registry.Find(ZoneKey{ZoneId{1}, ChannelId{1}});
        ASSERT_TRUE(found);
        Fill(1, 1, 2);
        EXPECT_EQ(found->Population(), 2) << "Find 가 돌려준 복사본도 같은 카운터를 본다";

        _registry.AddPopulation(ZoneKey{}, 5);
        _registry.AddPopulation(ZoneKey{ZoneId{4}, ChannelId{1}}, 5);
        EXPECT_EQ(found->Population(), 2) << "없는 키는 무시한다";
    }

    TEST_F(ZoneRegistryTest, LocatesZoneByCoordinatesAndEntryIsLowestZone)
    {
        Register(2, 1);
        Register(1, 2);
        Register(1, 1);
        EXPECT_EQ(_registry.FindZoneContaining(150.0f, 50.0f), ZoneId{2});
        EXPECT_EQ(_registry.FindZoneContaining(50.0f, 50.0f), ZoneId{1}) << "채널과 상관없이 존 번호";
        EXPECT_EQ(_registry.FindZoneContaining(50.0f, 150.0f), std::nullopt);

        const auto entry = _registry.FindEntryPoint();
        ASSERT_TRUE(entry);
        EXPECT_EQ(entry->zoneId, ZoneId{1});
        EXPECT_FLOAT_EQ(entry->x, 50.0f);
        EXPECT_FLOAT_EQ(entry->y, 50.0f);
    }

    TEST_F(ZoneRegistryTest, ReRegisteringResetsPopulation)
    {
        Register(1, 1);
        Fill(1, 1, 3);
        Register(1, 1);
        EXPECT_EQ(_registry.Find(ZoneKey{ZoneId{1}, ChannelId{1}})->Population(), 0)
            << "존 프로세스가 다시 뜨면 새로 센다";
    }
}
