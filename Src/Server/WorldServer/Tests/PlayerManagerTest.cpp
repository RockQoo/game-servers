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

    // 정상 흐름에서는 인증 확정 직전 검사(LoginProcessor::TryRefusePreviousConnection)가 먼저 걸러 둘째가 오지 않는다. 그래도 표 스스로 지킨다.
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
