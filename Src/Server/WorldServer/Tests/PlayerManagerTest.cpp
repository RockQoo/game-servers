#include <gtest/gtest.h>

#include <memory>
#include <thread>

#include "World/PlayerInfo.h"
#include "World/PlayerManager.h"

// 표(PlayerManager)와 끊기 표시(PlayerInfo)의 단위 테스트. 레인 없이 객체만 두드린다.
namespace
{
    using Common::PlayerId;

    const std::chrono::steady_clock::time_point kConnectedAt{};

    // ── 끊기 표시는 이긴 쪽 하나만(5차 리뷰 C1-02) ──────────────────────────────
    // 끊기 지시(W2GDisconnectClient)를 보내는 곳이 둘이다: 무패킷 시간 초과(옛 접속의 playerId BASIC 레인, BasicProcessor::OnKeepAliveExpired)와
    // 같은 계정 새 로그인(로그인 DB 레인, LoginProcessor::RefusePreviousConnection). 예전에는 둘 다 "IsDisconnectRequested 가 거짓이면
    // MarkDisconnectRequested 후 보낸다"(읽기와 쓰기가 따로)라 두 스레드가 함께 거짓을 보면 둘 다 보냈다. 이제 표시를 바꾸는 한 번의 연산
    // (TryMarkDisconnectRequested = exchange)의 결과로 보낼지를 정한다.
    TEST(PlayerInfoDisconnectMark, OnlyTheFirstMarkWins)
    {
        PlayerInfo player(1, nullptr, kConnectedAt);
        EXPECT_FALSE(player.IsDisconnectRequested());
        EXPECT_TRUE(player.TryMarkDisconnectRequested()) << "처음 세우는 쪽이 이긴다";
        EXPECT_TRUE(player.IsDisconnectRequested());
        EXPECT_FALSE(player.TryMarkDisconnectRequested()) << "두 번째는 진다(지시를 보내지 않는다)";
        EXPECT_TRUE(player.IsDisconnectRequested()) << "한 번 서면 내려가지 않는다";
    }

    // 두 스레드가 같은 접속에 동시에 표시를 세운다(두 레인이 겹치는 순간). 이긴 쪽은 늘 하나여야 한다.
    // 실제 레인 순서는 받침(WorldFlowHarness)으로 결정적으로 겹치게 못 만든다(읽기와 쓰기 사이에 끼울 자리가 없다) -- 그래서 객체를
    // 두 스레드에서 같이 두드려 센다. 읽기·쓰기가 따로였던 예전 모양은 이 TC 에서 이긴 쪽이 둘인 회차가 나왔다(수정 전 확인).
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

    // ── 한 playerId 에 접속 하나(5차 리뷰 C1-04) ────────────────────────────────
    // 정상 흐름에서는 인증 확정 직전 검사(LoginProcessor::RefusePreviousConnection)와 CompleteAuth 가 같은 playerId DB 레인이라 둘째가 오지
    // 않는다. 그래도 표 스스로 지킨다: 이미 다른 접속이 그 playerId 로 색인돼 있으면 덮어쓰지 않고, 둘째 접속은 playerId·인증 없이 그대로다.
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

        // 먼저 들어간 접속이 표에서 빠지면 그 자리에 들어갈 수 있다(퇴장 완료 뒤 다시 로그인).
        manager.Remove(1);
        EXPECT_EQ(manager.Get(playerId), nullptr);
        EXPECT_EQ(manager.CompleteAuth(second, playerId), PlayerManager::EAuthResult::Completed);
        EXPECT_EQ(manager.Get(playerId), second);
        EXPECT_TRUE(second->IsAuthenticated());
    }

    // 같은 접속이 같은 playerId 로 다시 확정하는 것은 덮어쓰기가 아니다(색인이 이미 그 객체). 끊겨 표에서 빠진 객체는 확정하지 않는다.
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
