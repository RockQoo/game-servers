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

namespace
{
    // kIsLocked 를 적었지만 값이 false: 잠금 없이 값 그대로 담겨야 한다.
    struct UnlockedProbeModel
    {
        static constexpr EPlayerModel kSlot = EPlayerModel::Currency;
        static constexpr bool kIsLocked = false;
    };

    // 칸 번호를 복사해 붙인 실수의 모양.
    struct SameSlotAsMailProbeModel
    {
        static constexpr EPlayerModel kSlot = EPlayerModel::Mail;
    };

    // ── 담는 타입: kIsLocked 의 값을 본다 ──
    static_assert(std::is_same_v<PlayerModelStorage<MailModel>, Core::RwLocked<MailModel>>);
    static_assert(std::is_same_v<PlayerModelStorage<CurrencyModel>, CurrencyModel>);
    static_assert(std::is_same_v<PlayerModelStorage<BagModel>, BagModel>);
    static_assert(std::is_same_v<PlayerModelStorage<LevelModel>, LevelModel>);
    static_assert(std::is_same_v<PlayerModelStorage<UnlockedProbeModel>, UnlockedProbeModel>);

    // ── 칸은 모델마다 하나 ── 칸 번호를 겹쳐 적어도 concept 는 막지 못하므로 모델 목록 검사가 막는다.
    static_assert(PlayerModelType<SameSlotAsMailProbeModel>);
    static_assert(IsEachSlotCoveredOnce<EPlayerModel, MailModel, CurrencyModel, BagModel, LevelModel>());
    // 겹침
    static_assert(!IsEachSlotCoveredOnce<EPlayerModel, MailModel, SameSlotAsMailProbeModel, BagModel, LevelModel>());
    // 빠짐
    static_assert(!IsEachSlotCoveredOnce<EPlayerModel, MailModel, CurrencyModel, BagModel>());

    class PlayerModelTest : public ::testing::Test
    {
    protected:
        [[nodiscard]] Player::SPtr MakeEmptyPlayer()
        {
            return std::make_shared<Player>(_worldLink, ClientRoute{.clientSessionId = Core::SessionId{1}},
                                            Common::PlayerId{1}, Common::ZoneId{1}, 0.0f, 0.0f,
                                            TestSupport::kTestClassSpec);
        }

        Core::SessionHolder _worldLink;
    };

    // 태스크 종류 6개를 한 작업 단위에 다 쌓고 실패시킨다: 콘텐츠 파일 Rollback 이 역순으로 되돌린다.
    TEST_F(PlayerModelTest, EveryTaskKindRollsBackWhenTheUnitOfWorkFails)
    {
        if (!Core::Ruid::IsInitialized())
        {
            Core::Ruid::Init(151);
        }

        const Common::MailInfo kept{Common::MailId{2001}, "kept", "body", 1, 9'999'999'999};
        const Common::LevelInfo startLevel{.level = 1, .exp = 10};
        const auto player = TestSupport::MakePlayer(
            _worldLink, Core::SessionId{1}, Common::PlayerId{1}, Common::ZoneId{1}, 0.0f, 0.0f,
            TestSupport::kTestClassSpec,
            TestSupport::PlayerStart{
                .level = startLevel,
                .currencies = {Common::CurrencyInfo{ECurrencyType::Gold, 100}},
                .items = {Common::ItemInfo{Common::ItemId{4097}, Common::ItemTemplateId{2}, 2}},
                .mails = {kept},
            });
        {
            ZoneUnitOfWork unitOfWork(player.get());
            ASSERT_EQ(player->Get<MailModel>().WLock()->AddMail(Common::MailInfo{{}, "new", "mail", 1, 9'999'999'999},
                                                                ZoneLimits{}.maxMailCount, unitOfWork),
                      EErrorCode::Success);
            ASSERT_EQ(player->Get<MailModel>().WLock()->RemoveMail(kept.mailId, unitOfWork, false),
                      EErrorCode::Success);
            ASSERT_EQ(player->Get<CurrencyModel>().AddCurrency(ECurrencyType::Gold, 50, unitOfWork),
                      EErrorCode::Success);
            // 있던 묶음 2 -> 5
            ASSERT_EQ(
                player->Get<BagModel>().AddItem(Common::ItemTemplateId{2}, 3, ZoneLimits{}.maxItemStack, unitOfWork),
                EErrorCode::Success);
            // 새 묶음
            ASSERT_EQ(
                player->Get<BagModel>().AddItem(Common::ItemTemplateId{3}, 1, ZoneLimits{}.maxItemStack, unitOfWork),
                EErrorCode::Success);
            player->Get<LevelModel>().SetLevel(Common::LevelInfo{.level = 2, .exp = 0}, unitOfWork);

            for (const auto type :
                 {Common::ETaskType::MailAdd, Common::ETaskType::MailDel, Common::ETaskType::CurrencyUpdate,
                  Common::ETaskType::ItemCount, Common::ETaskType::ItemAdd, Common::ETaskType::LevelUpdate})
            {
                ASSERT_EQ(std::ranges::count(unitOfWork.GetTasks(), static_cast<uint16_t>(type),
                                             [](const auto& task) { return task->Kind(); }),
                          1) << "종류마다 태스크 하나: " << static_cast<uint16_t>(type);
            }

            ASSERT_EQ(player->Get<CurrencyModel>().Get(ECurrencyType::Gold), 150);
            ASSERT_EQ(player->Get<LevelModel>().Get().level, 2);
            unitOfWork.SetError(EErrorCode::RequestAborted);
        }

        const auto& mailBox = player->Get<MailModel>();
        EXPECT_EQ(mailBox->Count(), 1u) << "MailAdd 는 지우고(New 의 mailId)";
        EXPECT_TRUE(mailBox->Contains(kept.mailId)) << "MailDel 은 Prev 로 되살린다";
        EXPECT_EQ(player->Get<CurrencyModel>().Get(ECurrencyType::Gold), 100) << "CurrencyUpdate 는 Prev 잔액으로";
        EXPECT_EQ(player->Get<BagModel>().CountOf(Common::ItemTemplateId{2}), 2) << "ItemCount 는 Prev 개수로";
        EXPECT_EQ(player->Get<BagModel>().CountOf(Common::ItemTemplateId{3}), 0) << "ItemAdd 는 New 묶음을 지운다";
        EXPECT_EQ(player->Get<BagModel>().GetStackCount(), 1u);
        EXPECT_EQ(player->Get<LevelModel>().Get(), startLevel) << "LevelUpdate 는 Prev 로";
    }
}
