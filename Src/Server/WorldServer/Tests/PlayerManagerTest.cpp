#include <gtest/gtest.h>

#include <memory>
#include <thread>

#include "World/PlayerInfo.h"
#include "World/PlayerManager.h"

// 레인 없이 객체만 두드린다.
namespace
{
    using Common::PlayerId;

    const std::chrono::steady_clock::time_point kConnectedAt{};

    // 끊기 지시를 보내는 곳이 둘이다(무패킷 시간 초과 = BASIC 레인, 같은 계정 새 로그인 = 로그인 DB 레인). 막는 것: 읽기와 쓰기가 따로면
    // 두 스레드가 함께 "아직 안 섰다"를 보고 둘 다 보낸다.
    TEST(PlayerInfoDisconnectMark, OnlyTheFirstMarkWins)
    {
        PlayerInfo player(1, nullptr, kConnectedAt);
        EXPECT_FALSE(player.IsDisconnectRequested());
        EXPECT_TRUE(player.TryMarkDisconnectRequested()) << "처음 세우는 쪽이 이긴다";
        EXPECT_TRUE(player.IsDisconnectRequested());
        EXPECT_FALSE(player.TryMarkDisconnectRequested()) << "두 번째는 진다(지시를 보내지 않는다)";
        EXPECT_TRUE(player.IsDisconnectRequested()) << "한 번 서면 내려가지 않는다";
    }

    // 받침(WorldFlowHarness)으로는 읽기와 쓰기 사이에 끼울 자리가 없어 결정적으로 못 겹친다 -- 객체를 두 스레드에서 같이 두드려 센다.
    // 읽기·쓰기가 따로였던 모양은 이 TC 에서 이긴 쪽이 둘인 회차가 나왔다.
    TEST(PlayerInfoDisconnectMark, ConcurrentMarksHaveExactlyOneWinner)
    {
        // 회차마다 스레드를 만들면 출발이 수십 us 어긋나 겹치지 않는다. 스레드 하나를 두고 회차 번호를 돌며 두 쪽이 같이 출발한다.
        constexpr int32_t kRounds = 200000;
        std::unique_ptr<PlayerInfo> current;
        std::atomic<int32_t> go{-1};
        std::atomic<int32_t> otherDone{-1};
        std::atomic<int32_t> winners{0};
        std::thread other([&] {
            for (int32_t round = 0; round < kRounds; ++round)
            {
                while (go.load(std::memory_order_acquire) != round)
                {
                }
                if (current->TryMarkDisconnectRequested())
                {
                    winners.fetch_add(1, std::memory_order_relaxed);
                }
                otherDone.store(round, std::memory_order_release);
            }
        });

        int32_t bothWon = 0;
        int32_t noneWon = 0;
        for (int32_t round = 0; round < kRounds; ++round)
        {
            current = std::make_unique<PlayerInfo>(1, nullptr, kConnectedAt);
            winners.store(0, std::memory_order_relaxed);
            go.store(round, std::memory_order_release);
            if (current->TryMarkDisconnectRequested())
            {
                winners.fetch_add(1, std::memory_order_relaxed);
            }
            while (otherDone.load(std::memory_order_acquire) != round)
            {
            }
            const auto won = winners.load(std::memory_order_relaxed);
            bothWon += won == 2 ? 1 : 0;
            noneWon += won == 0 ? 1 : 0;
        }
        other.join();
        EXPECT_EQ(bothWon, 0) << "둘 다 이겨 끊기 지시가 두 번 나간 회차";
        EXPECT_EQ(noneWon, 0) << "아무도 안 이겨 끊기 지시가 안 나간 회차";
    }

    // 정상 흐름에서는 인증 확정 직전 검사(LoginProcessor::RefusePreviousConnection)가 먼저 걸러 둘째가 오지 않는다. 그래도 표 스스로 지킨다.
    TEST(PlayerManagerCompleteAuth, DoesNotOverwriteAnotherConnectionsPlayerId)
    {
        PlayerManager manager;
        manager.Add(1, nullptr, kConnectedAt);
        manager.Add(2, nullptr, kConnectedAt);
        const auto first = manager.Get(Core::SessionId{1});
        const auto second = manager.Get(Core::SessionId{2});
        const PlayerId playerId{77};

        EXPECT_EQ(manager.CompleteAuth(first, playerId), PlayerManager::EAuthResult::Completed);
        EXPECT_EQ(manager.CompleteAuth(second, playerId), PlayerManager::EAuthResult::PlayerIdTaken);

        EXPECT_EQ(manager.Get(playerId), first) << "색인은 먼저 들어간 접속 그대로";
        EXPECT_FALSE(second->IsAuthenticated());
        EXPECT_FALSE(second->GetPlayerId().IsValid()) << "진 접속에는 playerId 를 세우지 않는다(레인 주인이 바뀌지 않는다)";
        EXPECT_EQ(manager.GetPlayerId(Core::SessionId{2}), PlayerId{});

        manager.Remove(1);
        EXPECT_EQ(manager.Get(playerId), nullptr);
        EXPECT_EQ(manager.CompleteAuth(second, playerId), PlayerManager::EAuthResult::Completed);
        EXPECT_EQ(manager.Get(playerId), second);
        EXPECT_TRUE(second->IsAuthenticated());
    }

    TEST(PlayerManagerCompleteAuth, SameObjectAgainCompletesAndARemovedObjectIsRefused)
    {
        PlayerManager manager;
        manager.Add(1, nullptr, kConnectedAt);
        const auto player = manager.Get(Core::SessionId{1});
        EXPECT_EQ(manager.CompleteAuth(player, PlayerId{5}), PlayerManager::EAuthResult::Completed);
        EXPECT_EQ(manager.CompleteAuth(player, PlayerId{5}), PlayerManager::EAuthResult::Completed);

        manager.Add(2, nullptr, kConnectedAt);
        const auto gone = manager.Get(Core::SessionId{2});
        manager.Remove(2);
        EXPECT_EQ(manager.CompleteAuth(gone, PlayerId{6}), PlayerManager::EAuthResult::Disconnected);
        EXPECT_EQ(manager.Get(PlayerId{6}), nullptr);
    }
}
