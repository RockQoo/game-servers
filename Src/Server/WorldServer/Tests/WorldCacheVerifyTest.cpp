#include <gtest/gtest.h>

#include "World/CurrencyCache.h"
#include "World/MailCache.h"
#include "World/PlayerInfo.h"

#include "Server/Common/Src/CurrencyType.h"
#include "Server/Common/Src/MailInfo.h"
#include "Server/Common/Src/TaskKind.h"

// World 캐시 Verify 의 거절 조건(리뷰 C1-01·C1-02). DB 없이 돈다 -- 캐시는 기본 상태에서 시작하고, 필요한 우편은 Apply 로 넣는다
// (Apply 가 채운 DB 명령은 실행하지 않고 버린다). 태스크 기록은 존과 같은 길(태스크 타입 + Common::MakeTaskRecord)로 만든다.
namespace
{
    constexpr Common::PlayerId kPlayerId{7};

    [[nodiscard]] Common::TaskRecord GoldRecord(const int64_t newValue, const int64_t prevValue)
    {
        return Common::MakeTaskRecord(Common::CurrencyUpdateTask(Common::CurrencyInfo{ECurrencyType::Gold, newValue},
                                                                 Common::CurrencyInfo{ECurrencyType::Gold, prevValue}));
    }

    [[nodiscard]] Common::MailInfo SampleMail(const int64_t mailId)
    {
        return Common::MailInfo{Common::MailId{mailId}, "title", "body", 1000, 2000};
    }

    // 우편 하나가 든 캐시. 존이 보낸 MailAdd 를 반영해 채운다.
    [[nodiscard]] MailCache CacheWith(const Common::MailInfo& mail)
    {
        MailCache cache;
        std::vector<Core::DbCommand> commands;
        cache.Apply(Common::MakeTaskRecord(Common::MailAddTask(mail, Common::MailInfo::kEmpty)), kPlayerId, commands);
        return cache;
    }
}

// 재화: New·Prev 의 종류가 다르면 거절한다(Prev 잔액이 캐시와 같아도).
TEST(WorldCacheVerifyTest, CurrencyRejectsDifferentTypes)
{
    const CurrencyCache cache;
    EXPECT_TRUE(cache.Verify(GoldRecord(10, 0))) << "캐시에 없는 종류는 0 으로 본다(첫 획득)";

    const auto mixed = Common::MakeTaskRecord(Common::CurrencyUpdateTask(
        Common::CurrencyInfo{ECurrencyType::Gold, 10}, Common::CurrencyInfo{static_cast<ECurrencyType>(2), 0}));
    EXPECT_FALSE(cache.Verify(mixed));
}

// 본문 읽기 실패(남는 바이트, 종류 불일치)는 Verify 가 거절한다.
TEST(WorldCacheVerifyTest, RejectsTrailingBytesAndKindMismatch)
{
    const CurrencyCache cache;
    auto trailing = GoldRecord(10, 0);
    trailing.payload.push_back(byte{0});
    EXPECT_FALSE(cache.Verify(trailing)) << "남는 바이트";

    // 같은 카테고리(재화)지만 세부 동작이 없는 종류 -- 카테고리로 이 캐시에 오지만 CurrencyUpdate 가 아니다.
    auto otherKind = GoldRecord(10, 0);
    otherKind.kind = Common::MakeTaskKind(Common::ETaskCategory::Currency, static_cast<Common::ECurrencyTask>(2));
    EXPECT_FALSE(cache.Verify(otherKind)) << "종류 불일치";
}

// 우편 추가: Prev 는 빈 값이어야 한다.
TEST(WorldCacheVerifyTest, MailAddRejectsNonEmptyPrev)
{
    const MailCache cache;
    const auto mail = SampleMail(11);
    EXPECT_TRUE(cache.Verify(Common::MakeTaskRecord(Common::MailAddTask(mail, Common::MailInfo::kEmpty))));
    EXPECT_FALSE(cache.Verify(Common::MakeTaskRecord(Common::MailAddTask(mail, mail))));
}

// 우편 삭제: New 는 빈 값이어야 한다(리뷰 C1-02 -- 추가의 Prev·새 묶음의 Prev 와 같은 규칙).
TEST(WorldCacheVerifyTest, MailDelRejectsNonEmptyNew)
{
    const auto mail = SampleMail(12);
    const auto cache = CacheWith(mail);
    EXPECT_TRUE(cache.Verify(Common::MakeTaskRecord(Common::MailDelTask(Common::MailInfo::kEmpty, mail))));
    EXPECT_FALSE(cache.Verify(Common::MakeTaskRecord(Common::MailDelTask(mail, mail))));
}

// 스트림 가운데 하나라도 어긋나면 PlayerInfo 가 스트림 전체를 버린다(앞의 맞는 태스크까지).
TEST(WorldCacheVerifyTest, PlayerInfoDropsWholeStreamOnOneBadTask)
{
    PlayerInfo player(Core::SessionId{1}, nullptr);
    player.SetPlayerId(kPlayerId);

    Common::Z2WUnitOfWorkStream stream{.requestId = 1, .tasks = {GoldRecord(10, 0)}};
    EXPECT_TRUE(player.VerifyUnitOfWork(stream)) << "맞는 태스크만 있으면 통과";

    const auto mail = SampleMail(13);
    stream.tasks.push_back(Common::MakeTaskRecord(Common::MailAddTask(mail, mail)));
    EXPECT_FALSE(player.VerifyUnitOfWork(stream)) << "MailAdd 의 Prev 가 빈 값이 아님";

    auto trailing = GoldRecord(10, 0);
    trailing.payload.push_back(byte{0});
    stream.tasks = {GoldRecord(10, 0), trailing};
    EXPECT_FALSE(player.VerifyUnitOfWork(stream)) << "남는 바이트";
}
