#include <gtest/gtest.h>

#include "World/ZoneRegistry.h"

#include "Server/Common/Gen/Limit.h"
#include "Server/Core/Src/Network/IoWorker.h"
#include "Server/Core/Src/Network/IPacketHandler.h"

// 존 연결(세션)은 비워 둔다: 고르기는 등록된 키와 인원 수만 본다(고스트 주인 확인만 진짜 세션을 쓴다).
namespace
{
    using Common::ChannelId;
    using Common::ZoneId;

    constexpr int32_t kCapacity = 2;

    // 시작하지 않은 세션은 처리기를 부르지 않는다.
    class NullPacketHandler final : public Core::IPacketHandler
    {
    public:
        void OnSessionOpened(const Core::Session::SPtr&) override {}
        void OnPacket(const Core::Session::SPtr&, const Core::PacketHeader&, const std::span<const byte>) override {}
        void OnClosed(const Core::Session::SPtr&, const std::error_code&) override {}
    };

    // 소켓 없이 만들고 Start 하지 않은 진짜 Session: 가짜와 달리 Id() 를 따라가는 RemoveBySession 을 불러도 안전하고,
    // 걸리는 작업이 없어 IoWorker 스레드도 띄우지 않는다. 워커·처리기는 세션보다 오래 살아야 해서 픽스처 멤버로 세션보다 먼저 둔다.
    class UnstartedSessions
    {
    public:
        [[nodiscard]] Core::Session::SPtr Make()
        {
            return std::make_shared<Core::Session>(_worker, INVALID_SOCKET, ++_lastId, _handler, std::string{},
                                                   Core::PacketLimits{.maxReceiveBody = static_cast<uint32_t>(Common::kMaxFrameBodyBytes),
                                                                    .maxSendBody = static_cast<uint32_t>(Common::kMaxFrameBodyBytes)});
        }

    private:
        Core::IoWorker _worker{0};
        NullPacketHandler _handler;
        Core::SessionId _lastId{0};
    };

    class ZoneRegistryTest : public ::testing::Test
    {
    protected:
        // zone 1~4 를 2x2 격자 칸(한 변 100)에 둔다. 같은 존의 채널들은 같은 사각형이다.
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

        UnstartedSessions _sessions;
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

    TEST_F(ZoneRegistryTest, ContainsAllIsTrueOnlyWhenEveryPointIsInSomeZoneAndFinite)
    {
        Register(1, 1);
        Register(2, 1);
        const std::vector<Common::Position> inside{{10.0f, 10.0f}, {150.0f, 50.0f}};
        const std::vector<Common::Position> oneOutside{{10.0f, 10.0f}, {50.0f, 150.0f}};
        const std::vector<Common::Position> notFinite{{std::numeric_limits<float>::quiet_NaN(), 10.0f}};
        EXPECT_TRUE(_registry.ContainsAll(inside));
        EXPECT_FALSE(_registry.ContainsAll(oneOutside));
        EXPECT_FALSE(_registry.ContainsAll(notFinite));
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

    // 띠(50)만큼 넓혀 겹치는 같은 채널의 존: 2x2 에선 대각선까지 셋 다.
    TEST_F(ZoneRegistryTest, GhostTargetsAreTheSameChannelZonesWithinTheBand)
    {
        for (const uint32_t zone : {1u, 2u, 3u, 4u})
        {
            Register(zone, 1);
        }
        Register(2, 2);
        // 존 2(x 100~200)에서 띠(50)보다 멀리 떨어진 존.
        _registry.Add(ZoneKey{ZoneId{9}, ChannelId{1}}, nullptr, 260.0f, 360.0f, 0.0f, 100.0f);

        const auto targets = _registry.FindGhostTargets(ZoneKey{ZoneId{1}, ChannelId{1}});
        std::vector<uint32_t> zones;
        for (const auto& target : targets)
        {
            EXPECT_EQ(target.key.channel, ChannelId{1});
            zones.push_back(target.key.zoneId.Value());
        }
        std::ranges::sort(zones);
        EXPECT_EQ(zones, (std::vector<uint32_t>{2, 3, 4}));

        const auto fromTwo = _registry.FindGhostTargets(ZoneKey{ZoneId{2}, ChannelId{1}});
        EXPECT_FALSE(std::ranges::any_of(fromTwo, [](const auto& target) { return target.key.zoneId == ZoneId{9}; }))
            << "60 떨어진 존은 띠 밖";
        EXPECT_TRUE(_registry.FindGhostTargets(ZoneKey{ZoneId{5}, ChannelId{1}}).empty()) << "등록 안 된 존";
    }

    TEST_F(ZoneRegistryTest, GhostTargetsFromOnlyAnswerTheOwnerSession)
    {
        const auto sessionA = _sessions.Make();
        const auto sessionB = _sessions.Make();
        const auto sessionC = _sessions.Make();
        const ZoneKey one{ZoneId{1}, ChannelId{1}};
        const ZoneKey two{ZoneId{2}, ChannelId{1}};
        _registry.Add(one, sessionA, 0.0f, 100.0f, 0.0f, 100.0f);
        _registry.Add(two, sessionB, 100.0f, 200.0f, 0.0f, 100.0f);

        const auto fromOwner = _registry.FindGhostTargetsFrom(one, sessionA);
        ASSERT_EQ(fromOwner.size(), 1u);
        EXPECT_EQ(fromOwner.front().key, two);
        EXPECT_EQ(fromOwner.front().zoneSession, sessionB);

        EXPECT_TRUE(_registry.FindGhostTargetsFrom(one, sessionB).empty()) << "존 2 의 연결이 존 1 번호로 보냈다";
        EXPECT_TRUE(_registry.FindGhostTargetsFrom(one, nullptr).empty());
        EXPECT_TRUE(_registry.FindGhostTargetsFrom(ZoneKey{ZoneId{5}, ChannelId{1}}, sessionA).empty()) << "등록 안 된 존";

        _registry.Add(one, sessionC, 0.0f, 100.0f, 0.0f, 100.0f);   // 존 1 프로세스가 다시 떴다
        EXPECT_TRUE(_registry.FindGhostTargetsFrom(one, sessionA).empty()) << "옛 연결이 늦게 보낸 조각";
        EXPECT_EQ(_registry.FindGhostTargetsFrom(one, sessionC).size(), 1u);

        // 옛 연결 A 의 끊김 처리가 새 연결 C 의 등록보다 늦게 온다: 존 키로 지우면 C 의 존이 조용히 사라진다.
        _registry.RemoveBySession(sessionA->Id());
        const auto reRegistered = _registry.Find(one);
        ASSERT_TRUE(reRegistered.has_value()) << "옛 연결의 늦은 끊김이 새 주인의 존을 지웠다";
        EXPECT_EQ(reRegistered->zoneSession, sessionC);
        EXPECT_EQ(_registry.FindGhostTargetsFrom(one, sessionC).size(), 1u) << "새 주인의 고스트 대상도 남는다";

        _registry.RemoveBySession(sessionC->Id());
        EXPECT_FALSE(_registry.Find(one).has_value()) << "끊긴 연결의 존은 지워졌다";
        EXPECT_TRUE(_registry.FindGhostTargetsFrom(one, sessionC).empty());
        // FindGhostTargets 는 존 2 가 없어도 빈 목록이라 다른 연결의 존이 남았는지는 직접 본다.
        const auto remaining = _registry.Find(two);
        ASSERT_TRUE(remaining.has_value()) << "다른 연결의 존은 남는다";
        EXPECT_EQ(remaining->zoneSession, sessionB);
        EXPECT_TRUE(_registry.FindGhostTargets(two).empty()) << "옆 존 1 이 없어 존 2 의 대상도 없다";
    }

    // from 이 없음 = 로그인 뒤 첫 배정.
    TEST_F(ZoneRegistryTest, MovePopulationMovesOnePersonBetweenZones)
    {
        Register(1, 1);
        Register(2, 1);
        Fill(1, 1, 3);
        const auto population = [this](const uint32_t zone)
        {
            return _registry.Find(ZoneKey{ZoneId{zone}, ChannelId{1}})->Population();
        };

        _registry.MovePopulation(ZoneKey{ZoneId{1}, ChannelId{1}}, ZoneKey{ZoneId{2}, ChannelId{1}});
        EXPECT_EQ(population(1), 2);
        EXPECT_EQ(population(2), 1);

        _registry.MovePopulation(ZoneKey{}, ZoneKey{ZoneId{2}, ChannelId{1}});
        EXPECT_EQ(population(1), 2);
        EXPECT_EQ(population(2), 2) << "from 이 IsNone 이면 to 만 오른다";

        _registry.MovePopulation(ZoneKey{ZoneId{2}, ChannelId{1}}, ZoneKey{ZoneId{7}, ChannelId{1}});
        EXPECT_EQ(population(2), 1) << "to 가 등록 안 된 존이어도 from 은 내린다";
    }
}
