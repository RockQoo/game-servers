#include <gtest/gtest.h>

#include "Player/BagModel.h"
#include "Player/CurrencyModel.h"
#include "Player/LevelModel.h"
#include "Player/MailModel.h"
#include "Player/Player.h"

#include "TestClasses.h"
#include "TestPlayer.h"

// 플레이어 모델 칸(Player/PlayerModel.h, Player::Get/AddModel)의 약속.
namespace
{
    // kLocked 를 적었지만 값이 false 인 모델(리뷰 C1-01). 잠금 없이 값 그대로 담겨야 한다.
    struct UnlockedProbeModel
    {
        static constexpr EPlayerModel kSlot = EPlayerModel::Currency;
        static constexpr bool kLocked = false;
    };

    // 우편과 같은 칸을 가리키는 모델(리뷰 C1-03). 칸 번호를 복사해 붙인 실수의 모양이다.
    struct SameSlotAsMailProbeModel
    {
        static constexpr EPlayerModel kSlot = EPlayerModel::Mail;
    };

    // ── 담는 타입: kLocked 의 값을 본다(리뷰 C1-01) ──
    static_assert(std::is_same_v<PlayerModelStorage<MailModel>, Core::RwLocked<MailModel>>);
    static_assert(std::is_same_v<PlayerModelStorage<CurrencyModel>, CurrencyModel>);
    static_assert(std::is_same_v<PlayerModelStorage<BagModel>, BagModel>);
    static_assert(std::is_same_v<PlayerModelStorage<LevelModel>, LevelModel>);
    static_assert(std::is_same_v<PlayerModelStorage<UnlockedProbeModel>, UnlockedProbeModel>);

    // ── 칸은 모델마다 하나(리뷰 C1-03) ── 칸 번호를 겹쳐 적어도 concept 는 막지 못하므로 모델 목록 검사가 막는다.
    static_assert(PlayerModelType<SameSlotAsMailProbeModel>);
    static_assert(CoversEachPlayerModelSlotOnce<MailModel, CurrencyModel, BagModel, LevelModel>());
    static_assert(!CoversEachPlayerModelSlotOnce<MailModel, SameSlotAsMailProbeModel, BagModel, LevelModel>());   // 겹침
    static_assert(!CoversEachPlayerModelSlotOnce<MailModel, CurrencyModel, BagModel>());                         // 빠짐

    class PlayerModelTest : public ::testing::Test
    {
    protected:
        [[nodiscard]] std::shared_ptr<Player> MakeEmptyPlayer()
        {
            return std::make_shared<Player>(_worldLink, Core::SessionId{1}, Common::PlayerId{1}, Common::ZoneId{1}, 0.0f, 0.0f,
                                            TestSupport::kTestClassSpec);
        }

        Core::SessionHolder _worldLink;
    };

    // 테스트 도우미(Tests/TestPlayer.h)가 제품 Init 과 같이 칸을 전부 채운다(리뷰 C1-06). 제품 입장 경로는 ZoneFlowTest 가 본다.
    TEST_F(PlayerModelTest, MakePlayerFillsEveryModelSlot)
    {
        const auto player = TestSupport::MakePlayer(_worldLink, Core::SessionId{1}, Common::PlayerId{1}, Common::ZoneId{1}, 0.0f, 0.0f,
                                                    TestSupport::kTestClassSpec);
        EXPECT_EQ(TestSupport::CountEmptyModels(*player), 0);
    }

    TEST_F(PlayerModelTest, FillingTheSameSlotTwiceThrows)
    {
        const auto player = MakeEmptyPlayer();
        player->AddModel<CurrencyModel>(std::vector<Common::CurrencyInfo>{});
        EXPECT_THROW(player->AddModel<CurrencyModel>(std::vector<Common::CurrencyInfo>{}), std::logic_error);
    }

    // 빈 칸 Get 은 그 자리에서 멈춘다(조용히 nullptr 를 쓰지 않는다). 테스트는 Release 라 assert 가 아니라 abort 로 멈춘다.
    TEST_F(PlayerModelTest, GettingAnEmptySlotStopsTheProcess)
    {
        GTEST_FLAG_SET(death_test_style, "threadsafe");
        const auto player = MakeEmptyPlayer();
        EXPECT_DEATH((void)player->Get<CurrencyModel>(), "");
    }
}
