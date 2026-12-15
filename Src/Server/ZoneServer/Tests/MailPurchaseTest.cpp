#include <gtest/gtest.h>

#include "TestClasses.h"
#include "TestPlayer.h"

#include "Player/CurrencyModel.h"
#include "Player/MailModel.h"
#include "Player/Player.h"
#include "Player/PlayerContext.h"
#include "Player/PlayerMail.h"
#include "Task/ZoneUnitOfWork.h"
#include "Zone/Zone.h"

#include "Server/Common/Src/ContentLimit.h"
#include "Server/Core/Src/Base/RUID.h"
#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Core/Src/Network/SessionHolder.h"
#include "Server/Core/Src/Task/UnitOfWork.h"

#include "TestUnitOfWork.h"

// 구매는 우편 넣기 → 골드 깎기 순서라, 골드가 모자라면 이미 넣은 우편을 ZoneUnitOfWork 가 스코프를 벗어나며 되돌려야 한다.
// World 연결은 비워 둔다(SessionHolder 가 비어 있으면 전송을 건너뛴다).
namespace
{
    constexpr int64_t kPriceGold = 100;

    class MailPurchaseTest : public ::testing::Test
    {
    protected:
        static void SetUpTestSuite()
        {
            // 요청마다 requestId(RUID)를 발급한다. 존 노드 번호 대역(100~)의 아무 값.
            if (!Core::Ruid::IsInitialized())
            {
                Core::Ruid::Init(150);
            }
        }

        [[nodiscard]] Player::SPtr MakePlayer(const int64_t gold, std::vector<Common::MailInfo> mails = {})
        {
            return TestSupport::MakePlayer(
                _worldLink, Core::SessionId{1}, Common::PlayerId{77}, Common::ZoneId{1}, 10.0f, 10.0f,
                TestSupport::kTestClassSpec,
                {.currencies = {Common::CurrencyInfo{Common::ECurrencyType::Gold, gold}}, .mails = std::move(mails)});
        }

        void Buy(Player& player, const int64_t price = kPriceGold)
        {
            const auto payloadBytes = Common::ToBytes(Common::C2ZMailBuy{
                .title = "산 우편",
                .body = "본문",
                .durationSec = ZoneLimits{}.mailDurationMinSec,
                .price = price,
            });
            _dispatcher.Dispatch(PacketId::C2ZMailBuy, PlayerContext{player, _zone, PacketId::C2ZMailBuy, payloadBytes},
                                 payloadBytes);
        }

        [[nodiscard]] static size_t MailCount(const Player& player) { return player.Get<MailModel>()->Count(); }

        [[nodiscard]] static int64_t Gold(const Player& player)
        {
            return player.Get<CurrencyModel>().Get(Common::ECurrencyType::Gold);
        }

        static PlayerPacketDispatcher MakeDispatcher()
        {
            PlayerPacketDispatcher dispatcher;
            PlayerMail::Register(dispatcher);
            return dispatcher;
        }

        PlayerPacketDispatcher _dispatcher = MakeDispatcher();
        Core::SessionHolder _worldLink;
        Zone _zone{ZoneDef{Common::ZoneId{1}, 0.0f, 100.0f, 0.0f, 100.0f}, _worldLink};
    };

    TEST_F(MailPurchaseTest, EnoughGoldAddsOneMailAndTakesPrice)
    {
        const auto player = MakePlayer(250);
        Buy(*player);
        EXPECT_EQ(MailCount(*player), 1u);
        EXPECT_EQ(Gold(*player), 150);
    }

    TEST_F(MailPurchaseTest, NotEnoughGoldRollsBackTheMailAlreadyAdded)
    {
        const auto player = MakePlayer(kPriceGold - 1);
        Buy(*player);
        EXPECT_EQ(MailCount(*player), 0u) << "골드 차감이 실패하면 먼저 넣은 우편이 되돌려진다";
        EXPECT_EQ(Gold(*player), kPriceGold - 1) << "골드도 그대로";
    }

    TEST_F(MailPurchaseTest, RollbackKeepsExistingMailsAsTheyWere)
    {
        const Common::MailInfo first{Common::MailId{1001}, "a", "b", 1, 9'999'999'999};
        const Common::MailInfo second{Common::MailId{1002}, "c", "d", 2, 9'999'999'999};
        const auto player = MakePlayer(0, {first, second});

        Buy(*player);

        const auto& mailBox = player->Get<MailModel>();
        EXPECT_EQ(mailBox->Count(), 2u);
        EXPECT_TRUE(mailBox->Contains(first.mailId));
        EXPECT_TRUE(mailBox->Contains(second.mailId)) << "되돌리기는 새로 넣은 것만 지운다";
        EXPECT_EQ(Gold(*player), 0);
    }

    TEST_F(MailPurchaseTest, PriceMismatchIsRejectedBeforeAnyChange)
    {
        // 클라이언트가 아는 가격이 서버와 다르면 아무것도 바꾸기 전에 거절한다(되돌릴 것이 없다).
        const auto player = MakePlayer(1000);
        Buy(*player, kPriceGold - 1);
        EXPECT_EQ(MailCount(*player), 0u);
        EXPECT_EQ(Gold(*player), 1000);
    }

    TEST_F(MailPurchaseTest, FullMailboxIsRejectedAndGoldIsKept)
    {
        std::vector<Common::MailInfo> mails;
        for (const auto index : std::views::iota(size_t{0}, ZoneLimits{}.maxMailCount))
        {
            mails.push_back(Common::MailInfo{Common::MailId{static_cast<int64_t>(index + 1)}, "t", "b", 1,
                                             9'999'999'999});
        }
        const auto player = MakePlayer(1000, std::move(mails));

        Buy(*player);

        EXPECT_EQ(MailCount(*player), ZoneLimits{}.maxMailCount);
        EXPECT_EQ(Gold(*player), 1000) << "우편을 못 넣었으면 골드도 깎지 않는다";
    }

    TEST_F(MailPurchaseTest, BuyingRepeatedlyStopsExactlyWhenGoldRunsOut)
    {
        const auto player = MakePlayer(kPriceGold * 3 + 50);
        for (int32_t i = 0; i < 5; ++i)
        {
            Buy(*player);
        }
        EXPECT_EQ(MailCount(*player), 3u) << "세 번은 성공하고 나머지 두 번은 되돌려진다";
        EXPECT_EQ(Gold(*player), 50);
    }

    TEST_F(MailPurchaseTest, RequestAbortedByAnExceptionRollsBack)
    {
        const auto player = MakePlayer(250);
        try
        {
            ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
            ASSERT_EQ(player->Get<CurrencyModel>().DecCurrency(Common::ECurrencyType::Gold, 100, unitOfWork),
                      EErrorCode::Success);
            throw std::runtime_error("처리 중 실패");
        }
        catch (const std::runtime_error&)
        {
        }
        EXPECT_EQ(Gold(*player), 250) << "예외로 끝난 요청의 변경은 되돌린다";
    }
}

// 만료 틱(PlayerMail::Tick)이 쓰기 잠금 한 번 안에서 부르는 묶음 함수를 모델에 바로 대고 본다.
// 태스크는 버리는 통(RollbackUnitOfWork)에 받고, 수를 세야 하는 곳만 RecordingUnitOfWork 를 쓴다.
namespace
{
    constexpr int64_t kNowUt = 1'000;

    using TestSupport::RecordingUnitOfWork;

    // 상한은 UnitOfWork 하나에 실리는 태스크 수라 Count 가 아니라 이것을 본다.
    [[nodiscard]] size_t MailDelTaskCount(const RecordingUnitOfWork& unitOfWork)
    {
        return TestSupport::CountTasks(unitOfWork, Common::ETaskType::MailDel);
    }

    [[nodiscard]] Common::MailInfo MailEndingAt(const int64_t id, const int64_t endUt)
    {
        return Common::MailInfo{Common::MailId{id}, "t", "b", 1, endUt};
    }

    TEST(MailExpireTest, RemovesUpToTheLimitAndTheRestOnTheNextTick)
    {
        constexpr size_t kExtra = 2;
        std::vector<Common::MailInfo> mails;
        for (const auto index : std::views::iota(size_t{0}, Common::kMaxMailTasksPerUnitOfWork + kExtra))
        {
            mails.push_back(MailEndingAt(static_cast<int64_t>(index + 1), kNowUt - 1));
        }
        MailModel mailBox(std::move(mails));
        ASSERT_TRUE(mailBox.HasExpired(kNowUt));

        RecordingUnitOfWork first;
        EXPECT_EQ(mailBox.RemoveExpiredMails(kNowUt, Common::kMaxMailTasksPerUnitOfWork, first), EErrorCode::Success);
        EXPECT_EQ(mailBox.Count(), kExtra) << "한 틱에는 상한만큼만 지운다";
        EXPECT_EQ(first.GetTasks().size(), Common::kMaxMailTasksPerUnitOfWork) << "UnitOfWork 하나에 상한만큼만 싣는다";
        EXPECT_EQ(MailDelTaskCount(first), Common::kMaxMailTasksPerUnitOfWork) << "지운 통마다 삭제 태스크 하나";
        EXPECT_TRUE(mailBox.HasExpired(kNowUt)) << "남은 것도 만료라 다음 틱이 이어서 지운다";

        RecordingUnitOfWork second;
        EXPECT_EQ(mailBox.RemoveExpiredMails(kNowUt, Common::kMaxMailTasksPerUnitOfWork, second), EErrorCode::Success);
        EXPECT_EQ(mailBox.Count(), 0u);
        EXPECT_EQ(second.GetTasks().size(), kExtra);
        EXPECT_EQ(MailDelTaskCount(second), kExtra);
        EXPECT_FALSE(mailBox.HasExpired(kNowUt)) << "비면 다음 만기가 없다";
    }

    // HasExpired(읽기 잠금)를 본 뒤 쓰기 잠금을 잡기 전에 BASIC 이 그 우편을 먼저 지웠다 -- 할 일이 없어 성공, 태스크도 없다.
    TEST(MailExpireTest, AlreadyRemovedMailEndsInSuccessWithNoTask)
    {
        MailModel mailBox({MailEndingAt(1, kNowUt - 1), MailEndingAt(2, kNowUt + 100)});
        ASSERT_TRUE(mailBox.HasExpired(kNowUt));

        Core::RollbackUnitOfWork basic;
        ASSERT_EQ(mailBox.RemoveMail(Common::MailId{1}, basic, false), EErrorCode::Success);
        // RemoveMail 이 다음 만기를 다시 잡지 못하면 틱마다 HasExpired 가 참이라 헛걸음으로 쓰기 잠금을 잡는다.
        EXPECT_FALSE(mailBox.HasExpired(kNowUt)) << "남은 2번은 아직 만기 전";
        EXPECT_TRUE(mailBox.HasExpired(kNowUt + 100)) << "다음 만기는 2번";

        Core::RollbackUnitOfWork tick;
        EXPECT_EQ(mailBox.RemoveExpiredMails(kNowUt, Common::kMaxMailTasksPerUnitOfWork, tick), EErrorCode::Success);
        EXPECT_TRUE(tick.IsEmpty()) << "지운 것이 없으면 태스크도 없다";
        EXPECT_EQ(mailBox.Count(), 1u);
    }

    TEST(MailExpireTest, PartialExpiryRecomputesTheNextExpiry)
    {
        MailModel mailBox({MailEndingAt(1, kNowUt), MailEndingAt(2, kNowUt + 50), MailEndingAt(3, kNowUt + 10)});

        Core::RollbackUnitOfWork tick;
        EXPECT_EQ(mailBox.RemoveExpiredMails(kNowUt, Common::kMaxMailTasksPerUnitOfWork, tick), EErrorCode::Success);
        EXPECT_FALSE(tick.IsEmpty());
        EXPECT_EQ(mailBox.Count(), 2u);
        EXPECT_FALSE(mailBox.Contains(Common::MailId{1}));
        EXPECT_FALSE(mailBox.HasExpired(kNowUt)) << "남은 것은 아직 만기 전";
        EXPECT_FALSE(mailBox.HasExpired(kNowUt + 9));
        EXPECT_TRUE(mailBox.HasExpired(kNowUt + 10)) << "다음 만기는 남은 것 중 가장 이른 3번";
    }

    // "본 수"로 끊으면 미만료를 지나친 만큼 덜 지운다. 처음 상한 통이 모두 만료면 그 버그를 못 가리므로 unordered_map 순서에
    // 기대지 않게 미만료를 훨씬 많이(상한x15) 넣고, 넣는 순서도 두 가지로 돌린다(MSVC 는 넣은 순서대로 돌아 만료 먼저만으로는
    // "본 수" 버그가 통과했다).
    TEST(MailExpireTest, MixedExpiryStopsAtTheLimitOfRemovedMails)
    {
        // 상한은 인자라 작은 수로 본다: 지금 kMaxMailTasksPerUnitOfWork 는 우편함 최대 통 수(기본 100)보다 커서 이 경우를 만들 수 없다.
        constexpr size_t kLimit = 3;
        constexpr size_t kExpired = kLimit + 1;
        constexpr size_t kNotExpired = kLimit * 15;
        static_assert(kExpired + kNotExpired <= ZoneLimits{}.maxMailCount);
        constexpr int64_t kLaterUt = kNowUt + 100;

        for (const bool isExpiredFirst : {true, false})
        {
            SCOPED_TRACE(isExpiredFirst ? "만료를 먼저 넣음" : "미만료를 먼저 넣음");
            std::vector<Common::MailInfo> mails;
            int64_t nextId = 1;
            const auto push = [&mails, &nextId](const size_t count, const int64_t endUt)
            {
                for ([[maybe_unused]] const auto index : std::views::iota(size_t{0}, count))
                {
                    mails.push_back(MailEndingAt(nextId++, endUt));
                }
            };
            if (isExpiredFirst)
            {
                push(kExpired, kNowUt - 1);
                push(kNotExpired, kLaterUt);
            }
            else
            {
                push(kNotExpired, kLaterUt);
                push(kExpired, kNowUt - 1);
            }
            MailModel mailBox(std::move(mails));

            RecordingUnitOfWork first;
            EXPECT_EQ(mailBox.RemoveExpiredMails(kNowUt, kLimit, first), EErrorCode::Success);
            EXPECT_EQ(MailDelTaskCount(first), kLimit) << "미만료가 섞여도 상한만큼 지운다";
            EXPECT_EQ(mailBox.Count(), kNotExpired + 1) << "만료 1통 + 미만료 전부가 남는다";
            EXPECT_TRUE(mailBox.HasExpired(kNowUt)) << "남은 만료 1통은 다음 틱에";

            RecordingUnitOfWork second;
            EXPECT_EQ(mailBox.RemoveExpiredMails(kNowUt, kLimit, second), EErrorCode::Success);
            EXPECT_EQ(MailDelTaskCount(second), 1u);
            EXPECT_EQ(mailBox.Count(), kNotExpired) << "미만료만 남는다";
            EXPECT_FALSE(mailBox.HasExpired(kNowUt));
            EXPECT_TRUE(mailBox.HasExpired(kLaterUt)) << "다음 만기는 미만료 우편";
        }
    }

    // 만료 틱(PlayerMail::Tick)과 같은 모양: 요청 없는 ZoneUnitOfWork 안에서 쓰기 잠금 한 줄로 부른다.
    TEST_F(MailPurchaseTest, ExpiryRollbackRestoresMailsAndNextExpiry)
    {
        const auto player = MakePlayer(
            0, {MailEndingAt(1, kNowUt - 1), MailEndingAt(2, kNowUt), MailEndingAt(3, kNowUt + 100)});
        {
            ZoneUnitOfWork unitOfWork(player.get());
            ASSERT_EQ(player->Get<MailModel>().WLock()->RemoveExpiredMails(kNowUt, Common::kMaxMailTasksPerUnitOfWork,
                                                                           unitOfWork),
                      EErrorCode::Success);
            ASSERT_EQ(MailCount(*player), 1u) << "만료된 1·2번을 지웠다";
            ASSERT_FALSE(player->Get<MailModel>()->HasExpired(kNowUt));
            unitOfWork.SetError(EErrorCode::RequestAborted);
        }
        EXPECT_EQ(MailCount(*player), 3u) << "실패로 끝나 지운 우편이 돌아온다";
        EXPECT_TRUE(player->Get<MailModel>()->Contains(Common::MailId{1}));
        EXPECT_TRUE(player->Get<MailModel>()->Contains(Common::MailId{2}));
        EXPECT_TRUE(player->Get<MailModel>()->HasExpired(kNowUt - 1)) << "다음 만기도 1번으로 돌아온다";
        EXPECT_FALSE(player->Get<MailModel>()->HasExpired(kNowUt - 2));
    }
}
