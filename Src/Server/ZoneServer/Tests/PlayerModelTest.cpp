#include <gtest/gtest.h>

#include "Player/BagModel.h"
#include "Player/CurrencyModel.h"
#include "Player/LevelModel.h"
#include "Player/MailModel.h"
#include "Player/Player.h"
#include "Task/ZoneUnitOfWork.h"

#include "Server/Common/Src/TaskKind.h"
#include "Server/Core/Src/Base/RUID.h"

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

    // 태스크 종류 6개가 모두 되돌려진다. 한 작업 단위에 MailAdd·MailDel·CurrencyUpdate·ItemCount·ItemAdd·LevelUpdate 를 다 쌓고 맨 아래
    // SetError 로 실패시키면 Player::RollbackUoW -> 콘텐츠 파일 Rollback 이 역순으로 각 태스크의 Value().Prev()/New() 로 되돌린다.
    TEST_F(PlayerModelTest, EveryTaskKindRollsBackWhenTheUnitOfWorkFails)
    {
        if (!Core::Ruid::Initialized())
        {
            Core::Ruid::Init(151);
        }

        const Common::MailInfo kept{Common::MailId{2001}, "kept", "body", 1, 9'999'999'999};
        const Common::LevelInfo startLevel{.level = 1, .exp = 10};
        const auto player = TestSupport::MakePlayer(_worldLink, Core::SessionId{1}, Common::PlayerId{1}, Common::ZoneId{1}, 0.0f, 0.0f,
                                                    TestSupport::kTestClassSpec,
                                                    TestSupport::PlayerStart{
                                                        .level = startLevel,
                                                        .currencies = {Common::CurrencyInfo{ECurrencyType::Gold, 100}},
                                                        .items = {Common::ItemInfo{Common::ItemId{4097}, EItemType::Fur, 2}},
                                                        .mails = {kept},
                                                    });
        {
            ZoneUnitOfWork unitOfWork(player.get());
            ASSERT_EQ(player->Get<MailModel>().WLock()->AddMail(Common::MailInfo{{}, "new", "mail", 1, 9'999'999'999}, ZoneLimits{}.maxMailCount, unitOfWork),
                      EErrorCode::Success);
            ASSERT_EQ(player->Get<MailModel>().WLock()->RemoveMail(kept.mailId, unitOfWork, false), EErrorCode::Success);
            ASSERT_EQ(player->Get<CurrencyModel>().AddCurrency(ECurrencyType::Gold, 50, unitOfWork), EErrorCode::Success);
            ASSERT_EQ(player->Get<BagModel>().AddItem(EItemType::Fur, 3, ZoneLimits{}.maxItemStack, unitOfWork), EErrorCode::Success);    // 있던 묶음 2 -> 5
            ASSERT_EQ(player->Get<BagModel>().AddItem(EItemType::Claw, 1, ZoneLimits{}.maxItemStack, unitOfWork), EErrorCode::Success);   // 새 묶음
            player->Get<LevelModel>().SetLevel(Common::LevelInfo{.level = 2, .exp = 0}, unitOfWork);

            for (const auto type : {Common::ETaskType::MailAdd, Common::ETaskType::MailDel, Common::ETaskType::CurrencyUpdate,
                                    Common::ETaskType::ItemCount, Common::ETaskType::ItemAdd, Common::ETaskType::LevelUpdate})
            {
                ASSERT_EQ(std::ranges::count(unitOfWork.GetTasks(), static_cast<uint16_t>(type), [](const auto& task) { return task->Kind(); }), 1)
                    << "종류마다 태스크 하나: " << static_cast<uint16_t>(type);
            }

            ASSERT_EQ(player->Get<CurrencyModel>().Get(ECurrencyType::Gold), 150);
            ASSERT_EQ(player->Get<LevelModel>().Get().level, 2);
            unitOfWork.SetError(EErrorCode::RequestAborted);
        }

        const auto& mailBox = player->Get<MailModel>();
        EXPECT_EQ(mailBox->Count(), 1u) << "MailAdd 는 지우고(New 의 mailId)";
        EXPECT_TRUE(mailBox->Contains(kept.mailId)) << "MailDel 은 Prev 로 되살린다";
        EXPECT_EQ(player->Get<CurrencyModel>().Get(ECurrencyType::Gold), 100) << "CurrencyUpdate 는 Prev 잔액으로";
        EXPECT_EQ(player->Get<BagModel>().CountOf(EItemType::Fur), 2) << "ItemCount 는 Prev 개수로";
        EXPECT_EQ(player->Get<BagModel>().CountOf(EItemType::Claw), 0) << "ItemAdd 는 New 묶음을 지운다";
        EXPECT_EQ(player->Get<BagModel>().GetStackCount(), 1u);
        EXPECT_EQ(player->Get<LevelModel>().Get(), startLevel) << "LevelUpdate 는 Prev 로";
    }
}
