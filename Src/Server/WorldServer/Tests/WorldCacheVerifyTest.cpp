#include <gtest/gtest.h>

#include "World/CurrencyCache.h"
#include "World/ItemCache.h"
#include "World/LevelCache.h"
#include "World/MailCache.h"
#include "World/PlayerInfo.h"

#include "Server/Common/Gen/Item.h"
#include "Server/Common/Src/ItemInfo.h"
#include "Server/Common/Src/LevelInfo.h"
#include "Server/Common/Gen/Info.h"
#include "Server/Common/Src/TaskKind.h"

// DB 없이 돈다: 필요한 우편·묶음은 Apply 로 넣고 Apply 가 채운 DB 명령은 버린다.
namespace
{
    using Common::ETaskVerifyResult;

    constexpr Common::PlayerId kPlayerId{7};

    // 여기 쓰는 값은 모두 상한 안이라 value() 가 실패하지 않는다.
    template <typename TTask>
    [[nodiscard]] Common::TaskRecord Record(const TTask& task)
    {
        return Common::MakeTaskRecord(task).value();
    }

    [[nodiscard]] Common::TaskRecord GoldRecord(const int64_t newValue, const int64_t prevValue)
    {
        return Record(Common::CurrencyUpdateTask(Common::CurrencyInfo{ECurrencyType::Gold, newValue},
                                                 Common::CurrencyInfo{ECurrencyType::Gold, prevValue}));
    }

    [[nodiscard]] Common::MailInfo SampleMail(const int64_t mailId)
    {
        return Common::MailInfo{Common::MailId{mailId}, "title", "body", 1000, 2000};
    }

    [[nodiscard]] MailCache CacheWith(const Common::MailInfo& mail)
    {
        MailCache cache;
        std::vector<Core::DbCommand> commands;
        cache.Apply(Record(Common::MailAddTask(mail, Common::MailInfo::kEmpty)), kPlayerId, commands);
        return cache;
    }

    [[nodiscard]] ItemCache ItemCacheWith(const Common::ItemInfo& item)
    {
        ItemCache cache;
        std::vector<Core::DbCommand> commands;
        cache.Apply(Record(Common::ItemAddTask(item, Common::ItemInfo::kEmpty)), kPlayerId, commands);
        return cache;
    }

    // 카테고리로는 그 캐시에 오지만 이 빌드가 모르는 세부 종류.
    [[nodiscard]] Common::TaskRecord WithKind(Common::TaskRecord record, const Common::ETaskCategory category,
                                              const uint8_t subTask)
    {
        record.kind = Common::MakeTaskKind(category, subTask);
        return record;
    }
}

// Prev 잔액이 캐시와 같아도 거절한다.
TEST(WorldCacheVerifyTest, CurrencyRejectsDifferentTypes)
{
    const CurrencyCache cache;
    EXPECT_EQ(cache.Verify(GoldRecord(10, 0)), ETaskVerifyResult::Ok) << "캐시에 없는 종류는 0 으로 본다(첫 획득)";
    EXPECT_EQ(cache.Verify(GoldRecord(10, 5)), ETaskVerifyResult::Mismatch) << "Prev 잔액이 캐시와 다름";

    const auto mixed = Record(Common::CurrencyUpdateTask(
        Common::CurrencyInfo{ECurrencyType::Gold, 10}, Common::CurrencyInfo{static_cast<ECurrencyType>(2), 0}));
    EXPECT_EQ(cache.Verify(mixed), ETaskVerifyResult::Mismatch);
}

TEST(WorldCacheVerifyTest, RejectsMalformedBodyAndUnknownKindWithTheirReason)
{
    const CurrencyCache cache;
    auto trailing = GoldRecord(10, 0);
    trailing.payload.push_back(byte{0});
    EXPECT_EQ(cache.Verify(trailing), ETaskVerifyResult::Malformed) << "남는 바이트";

    auto shortRecord = GoldRecord(10, 0);
    shortRecord.payload.pop_back();
    EXPECT_EQ(cache.Verify(shortRecord), ETaskVerifyResult::Malformed) << "모자란 바이트";

    EXPECT_EQ(cache.Verify(WithKind(GoldRecord(10, 0), Common::ETaskCategory::Currency, 2)),
              ETaskVerifyResult::UnknownKind) << "재화의 모르는 세부 종류";

    const LevelCache levelCache;
    const auto level = Record(Common::LevelUpdateTask(Common::LevelInfo{.level = 1, .exp = 5}, Common::kStartLevel));
    EXPECT_EQ(levelCache.Verify(WithKind(level, Common::ETaskCategory::Level, 2)),
              ETaskVerifyResult::UnknownKind) << "레벨의 모르는 세부 종류";

    const MailCache mailCache;
    const auto mail = Record(Common::MailAddTask(SampleMail(11), Common::MailInfo::kEmpty));
    EXPECT_EQ(mailCache.Verify(WithKind(mail, Common::ETaskCategory::Mail, 3)),
              ETaskVerifyResult::UnknownKind) << "우편의 모르는 세부 종류";

    const ItemCache itemCache;
    const auto item = Record(Common::ItemAddTask(Common::ItemInfo{Common::ItemId{31}, Common::ItemTemplateId{2}, 3},
                                                 Common::ItemInfo::kEmpty));
    EXPECT_EQ(itemCache.Verify(WithKind(item, Common::ETaskCategory::Item, 4)),
              ETaskVerifyResult::UnknownKind) << "아이템의 모르는 세부 종류";
}

TEST(WorldCacheVerifyTest, MailAddRejectsNonEmptyPrevAndExistingId)
{
    const MailCache cache;
    const auto mail = SampleMail(11);
    EXPECT_EQ(cache.Verify(Record(Common::MailAddTask(mail, Common::MailInfo::kEmpty))), ETaskVerifyResult::Ok);
    EXPECT_EQ(cache.Verify(Record(Common::MailAddTask(mail, mail))), ETaskVerifyResult::Mismatch);

    const auto held = SampleMail(12);
    const auto withHeld = CacheWith(held);
    EXPECT_EQ(withHeld.Verify(Record(Common::MailAddTask(held, Common::MailInfo::kEmpty))), ETaskVerifyResult::Mismatch)
        << "이미 캐시에 있는 mailId 추가";
}

TEST(WorldCacheVerifyTest, MailDelRejectsNonEmptyNew)
{
    const auto mail = SampleMail(12);
    const auto cache = CacheWith(mail);
    EXPECT_EQ(cache.Verify(Record(Common::MailDelTask(Common::MailInfo::kEmpty, mail))), ETaskVerifyResult::Ok);
    EXPECT_EQ(cache.Verify(Record(Common::MailDelTask(mail, mail))), ETaskVerifyResult::Mismatch);
}

// 같은 id 라도 제목·본문·시각이 다르면 존과 어긋난 것이다.
TEST(WorldCacheVerifyTest, MailDelRejectsPrevDifferentFromCache)
{
    const auto mail = SampleMail(12);
    const auto cache = CacheWith(mail);

    auto otherTitle = mail;
    otherTitle.title = "other";
    EXPECT_EQ(cache.Verify(Record(Common::MailDelTask(Common::MailInfo::kEmpty, otherTitle))),
              ETaskVerifyResult::Mismatch) << "제목이 다름";

    auto otherEnd = mail;
    otherEnd.endUt += 1;
    EXPECT_EQ(cache.Verify(Record(Common::MailDelTask(Common::MailInfo::kEmpty, otherEnd))),
              ETaskVerifyResult::Mismatch) << "만료 시각이 다름";

    EXPECT_EQ(cache.Verify(Record(Common::MailDelTask(Common::MailInfo::kEmpty, SampleMail(99)))),
              ETaskVerifyResult::Mismatch) << "캐시에 없는 우편";
}

TEST(WorldCacheVerifyTest, ItemAddRejectsNonEmptyPrevAndExistingId)
{
    const ItemCache cache;
    const Common::ItemInfo stack{Common::ItemId{31}, Common::ItemTemplateId{2}, 3};
    EXPECT_EQ(cache.Verify(Record(Common::ItemAddTask(stack, Common::ItemInfo::kEmpty))), ETaskVerifyResult::Ok);
    EXPECT_EQ(cache.Verify(Record(Common::ItemAddTask(stack, stack))), ETaskVerifyResult::Mismatch);

    const Common::ItemInfo held{Common::ItemId{32}, Common::ItemTemplateId{2}, 2};
    const auto withHeld = ItemCacheWith(held);
    EXPECT_EQ(withHeld.Verify(Record(Common::ItemAddTask(Common::ItemInfo{held.itemId, Common::ItemTemplateId{2}, 1},
                                                         Common::ItemInfo::kEmpty))),
              ETaskVerifyResult::Mismatch) << "이미 캐시에 있는 itemId 추가";
}

TEST(WorldCacheVerifyTest, ItemCountRejectsMismatch)
{
    const Common::ItemId itemId{32};
    const auto cache = ItemCacheWith(Common::ItemInfo{itemId, Common::ItemTemplateId{2}, 2});
    EXPECT_EQ(cache.Verify(Record(Common::ItemCountTask(Common::ItemInfo{itemId, Common::ItemTemplateId{2}, 3},
                                                        Common::ItemInfo{itemId, Common::ItemTemplateId{2}, 2}))),
              ETaskVerifyResult::Ok) << "맞는 개수 변경";

    EXPECT_EQ(cache.Verify(Record(Common::ItemCountTask(Common::ItemInfo{itemId, Common::ItemTemplateId{2}, 3},
                                                        Common::ItemInfo{itemId, Common::ItemTemplateId{3}, 2}))),
              ETaskVerifyResult::Mismatch) << "New·Prev 종류가 다름";

    EXPECT_EQ(cache.Verify(Record(Common::ItemCountTask(Common::ItemInfo{itemId, Common::ItemTemplateId{3}, 3},
                                                        Common::ItemInfo{itemId, Common::ItemTemplateId{3}, 2}))),
              ETaskVerifyResult::Mismatch) << "Prev 종류가 캐시와 다름";

    EXPECT_EQ(cache.Verify(Record(Common::ItemCountTask(Common::ItemInfo{itemId, Common::ItemTemplateId{2}, 5},
                                                        Common::ItemInfo{itemId, Common::ItemTemplateId{2}, 3}))),
              ETaskVerifyResult::Mismatch) << "Prev 개수가 캐시와 다름";

    EXPECT_EQ(
        cache.Verify(Record(Common::ItemCountTask(Common::ItemInfo{Common::ItemId{33}, Common::ItemTemplateId{2}, 3},
                                                  Common::ItemInfo{itemId, Common::ItemTemplateId{2}, 2}))),
        ETaskVerifyResult::Mismatch) << "New·Prev itemId 가 다름";

    EXPECT_EQ(
        cache.Verify(Record(Common::ItemCountTask(Common::ItemInfo{Common::ItemId{99}, Common::ItemTemplateId{2}, 3},
                                                  Common::ItemInfo{Common::ItemId{99}, Common::ItemTemplateId{2}, 2}))),
        ETaskVerifyResult::Mismatch) << "캐시에 없는 묶음";
}

TEST(WorldCacheVerifyTest, ItemDelNeedsAnEmptyNewAndThePrevTheCacheHolds)
{
    const Common::ItemId itemId{32};
    const Common::ItemInfo held{itemId, Common::ItemTemplateId{4}, 2};
    auto cache = ItemCacheWith(held);
    EXPECT_EQ(cache.Verify(Record(Common::ItemDelTask(Common::ItemInfo::kEmpty, held))), ETaskVerifyResult::Ok);

    EXPECT_EQ(cache.Verify(Record(Common::ItemDelTask(held, held))), ETaskVerifyResult::Mismatch) << "New 가 빈 값이 아님";
    EXPECT_EQ(cache.Verify(Record(Common::ItemDelTask(Common::ItemInfo::kEmpty,
                                                      Common::ItemInfo{itemId, Common::ItemTemplateId{4}, 1}))),
              ETaskVerifyResult::Mismatch) << "Prev 개수가 캐시와 다름";
    EXPECT_EQ(cache.Verify(Record(Common::ItemDelTask(Common::ItemInfo::kEmpty,
                                                      Common::ItemInfo{itemId, Common::ItemTemplateId{5}, 2}))),
              ETaskVerifyResult::Mismatch) << "Prev 종류가 캐시와 다름";
    EXPECT_EQ(cache.Verify(Record(Common::ItemDelTask(
                  Common::ItemInfo::kEmpty, Common::ItemInfo{Common::ItemId{99}, Common::ItemTemplateId{4}, 2}))),
              ETaskVerifyResult::Mismatch) << "캐시에 없는 묶음";

    // 적용하면 캐시에서 빠지고 소프트 삭제 SP 한 줄이 나간다. 같은 삭제를 다시 보내면 어긋남이다.
    std::vector<Core::DbCommand> commands;
    const auto record = Record(Common::ItemDelTask(Common::ItemInfo::kEmpty, held));
    cache.Apply(record, Common::PlayerId{7}, commands);
    ASSERT_EQ(commands.size(), 1u);
    EXPECT_EQ(commands[0].procedure, "dbo.usp_items_delete");
    EXPECT_EQ(cache.Find(itemId), nullptr);
    EXPECT_EQ(cache.Verify(record), ETaskVerifyResult::Mismatch);
}

TEST(WorldCacheVerifyTest, LevelRejectsPrevMismatch)
{
    // 시작 값(kStartLevel = 1레벨, 경험치 0)
    const LevelCache cache;
    EXPECT_EQ(cache.Verify(Record(Common::LevelUpdateTask(
        Common::LevelInfo{.level = 1, .exp = 5}, Common::kStartLevel))), ETaskVerifyResult::Ok);
    EXPECT_EQ(cache.Verify(Record(Common::LevelUpdateTask(Common::LevelInfo{.level = 1, .exp = 9},
                                                          Common::LevelInfo{.level = 1, .exp = 5}))),
              ETaskVerifyResult::Mismatch) << "경험치가 다름";
    EXPECT_EQ(cache.Verify(Record(Common::LevelUpdateTask(Common::LevelInfo{.level = 3, .exp = 0},
                                                          Common::LevelInfo{.level = 2, .exp = 0}))),
              ETaskVerifyResult::Mismatch) << "레벨이 다름";
}

TEST(WorldCacheVerifyTest, PlayerInfoDropsWholeStreamOnOneBadTask)
{
    PlayerInfo player(Core::SessionId{1}, nullptr, std::chrono::steady_clock::time_point{});
    player.SetPlayerId(kPlayerId);

    Common::Z2WUnitOfWorkStream stream{.requestId = 1, .tasks = {GoldRecord(10, 0)}};
    EXPECT_TRUE(player.IsUnitOfWorkValid(stream)) << "맞는 태스크만 있으면 통과";

    const auto mail = SampleMail(13);
    stream.tasks.push_back(Record(Common::MailAddTask(mail, mail)));
    EXPECT_FALSE(player.IsUnitOfWorkValid(stream)) << "MailAdd 의 Prev 가 빈 값이 아님";

    auto trailing = GoldRecord(10, 0);
    trailing.payload.push_back(byte{0});
    stream.tasks = {GoldRecord(10, 0), trailing};
    EXPECT_FALSE(player.IsUnitOfWorkValid(stream)) << "남는 바이트";

    auto unknownCategory = GoldRecord(10, 0);
    unknownCategory.kind = Common::MakeTaskKind(static_cast<Common::ETaskCategory>(99), 1);
    stream.tasks = {GoldRecord(10, 0), unknownCategory};
    EXPECT_FALSE(player.IsUnitOfWorkValid(stream)) << "모르는 카테고리";
}

// Verify 거절은 버그 신호라 그 Error 한 줄만으로 원인을 볼 수 있어야 한다. 테스트의 로그는 콘솔로 나가 stdout 을 잡는다.
namespace
{
    [[nodiscard]] std::string RejectLine(const PlayerInfo& player, const Common::Z2WUnitOfWorkStream& stream)
    {
        ::testing::internal::CaptureStdout();
        const bool isAccepted = player.IsUnitOfWorkValid(stream);
        const auto output = ::testing::internal::GetCapturedStdout();
        EXPECT_FALSE(isAccepted);

        std::istringstream lines(output);
        std::string line;
        while (std::getline(lines, line))
        {
            if (line.find("스트림 전체를 버린다") != std::string::npos)
            {
                return line;
            }
        }
        return {};
    }
}

TEST(WorldCacheVerifyTest, RejectLogCarriesReasonPrevAndCachedValues)
{
    PlayerInfo player(Core::SessionId{1}, nullptr, std::chrono::steady_clock::time_point{});
    player.SetPlayerId(kPlayerId);
    std::vector<Core::DbCommand> commands;
    player.currencyCache.Apply(GoldRecord(250, 0), kPlayerId, commands);

    {
        const auto line = RejectLine(player,
                                     Common::Z2WUnitOfWorkStream{.requestId = 41, .tasks = {GoldRecord(100, 150)}});
        ASSERT_FALSE(line.empty());
        EXPECT_NE(line.find("[ERROR]"), std::string::npos) << line;
        EXPECT_NE(line.find("RequestId : 41"), std::string::npos) << line;
        EXPECT_NE(line.find("Reason : Mismatch"), std::string::npos) << line;
        EXPECT_NE(line.find("New : type=1 amount=100"), std::string::npos) << line;
        EXPECT_NE(line.find("Prev : type=1 amount=150"), std::string::npos) << line;
        EXPECT_NE(line.find("Cached : type=1 amount=250"), std::string::npos) << line;
    }

    {
        const auto level = Record(
            Common::LevelUpdateTask(Common::LevelInfo{.level = 1, .exp = 9}, Common::LevelInfo{.level = 1, .exp = 5}));
        const auto line = RejectLine(player, Common::Z2WUnitOfWorkStream{.requestId = 42, .tasks = {level}});
        EXPECT_NE(line.find("Reason : Mismatch"), std::string::npos) << line;
        EXPECT_NE(line.find("Prev : level=1 exp=5"), std::string::npos) << line;
        EXPECT_NE(line.find("Cached : level=1 exp=0"), std::string::npos) << line;
    }

    {
        const auto count = Record(
            Common::ItemCountTask(Common::ItemInfo{Common::ItemId{99}, Common::ItemTemplateId{2}, 3},
                                  Common::ItemInfo{Common::ItemId{99}, Common::ItemTemplateId{2}, 2}));
        const auto line = RejectLine(player, Common::Z2WUnitOfWorkStream{.requestId = 43, .tasks = {count}});
        EXPECT_NE(line.find("Reason : Mismatch"), std::string::npos) << line;
        EXPECT_NE(line.find(std::format("Prev : itemId=99 template=2 count=2")), std::string::npos) << line;
        EXPECT_NE(line.find("Cached : itemId=99 없음"), std::string::npos) << line;
    }

    {
        const auto mail = SampleMail(13);
        const auto line = RejectLine(
            player, Common::Z2WUnitOfWorkStream{.requestId = 44, .tasks = {Record(Common::MailAddTask(mail, mail))}});
        EXPECT_NE(line.find("Reason : Mismatch"), std::string::npos) << line;
        // FNV-1a 32비트라 실행·빌드가 달라도 같은 값이다. 원문은 싣지 않는다.
        EXPECT_NE(
            line.find("Prev : mailId=13 titleBytes=5 titleHash=9865b509 bodyBytes=4 bodyHash=dbaa7975 "
                      "sendUt=1000 endUt=2000"),
            std::string::npos) << line;
        EXPECT_NE(line.find("Cached : mailId=13 없음"), std::string::npos) << line;
    }

    {
        auto trailing = GoldRecord(10, 250);
        trailing.payload.push_back(byte{0});
        const auto line = RejectLine(player, Common::Z2WUnitOfWorkStream{.requestId = 45, .tasks = {trailing}});
        EXPECT_NE(line.find("Reason : Malformed"), std::string::npos) << line;
        EXPECT_NE(line.find("Prev : -"), std::string::npos) << line;
    }
}

// 캐시의 같은 자리를 고르는 쪽이 다르다(ItemAdd = New 의 itemId, MailDel = Prev 의 mailId). 서로 바꿔 쓰면 Cached 가 달라지는 값으로 본다.
TEST(WorldCacheVerifyTest, RejectLogPicksTheSameSlotAsVerifyForItemAddAndMailDel)
{
    PlayerInfo player(Core::SessionId{1}, nullptr, std::chrono::steady_clock::time_point{});
    player.SetPlayerId(kPlayerId);
    std::vector<Core::DbCommand> commands;
    const Common::ItemInfo held{Common::ItemId{31}, Common::ItemTemplateId{2}, 3};
    player.itemCache.Apply(Record(Common::ItemAddTask(held, Common::ItemInfo::kEmpty)), kPlayerId, commands);

    {
        const auto add = Record(
            Common::ItemAddTask(Common::ItemInfo{held.itemId, Common::ItemTemplateId{2}, 1}, Common::ItemInfo::kEmpty));
        const auto line = RejectLine(player, Common::Z2WUnitOfWorkStream{.requestId = 51, .tasks = {add}});
        EXPECT_NE(line.find("Reason : Mismatch"), std::string::npos) << line;
        EXPECT_NE(line.find(std::format("New : itemId=31 template=2 count=1")), std::string::npos) << line;
        EXPECT_NE(line.find("Prev : 없음"), std::string::npos) << line;
        EXPECT_NE(line.find(std::format("Cached : itemId=31 template=2 count=3")), std::string::npos) << line;
    }

    {
        const auto del = Record(Common::MailDelTask(Common::MailInfo::kEmpty, SampleMail(77)));
        const auto line = RejectLine(player, Common::Z2WUnitOfWorkStream{.requestId = 52, .tasks = {del}});
        EXPECT_NE(line.find("Reason : Mismatch"), std::string::npos) << line;
        EXPECT_NE(line.find("New : 없음"), std::string::npos) << line;
        EXPECT_NE(line.find("Prev : mailId=77 "), std::string::npos) << line;
        EXPECT_NE(line.find("Cached : mailId=77 없음"), std::string::npos) << line;
    }
}

// 막는 것: 바이트 수만 적으면 글만 다른 Prev 와 Cached 가 같은 글로 찍혀 어디가 갈렸는지 못 본다.
TEST(WorldCacheVerifyTest, RejectLogTellsMailsApartWhenOnlyTheTextDiffers)
{
    PlayerInfo player(Core::SessionId{1}, nullptr, std::chrono::steady_clock::time_point{});
    player.SetPlayerId(kPlayerId);
    std::vector<Core::DbCommand> commands;
    const Common::MailInfo cached{Common::MailId{13}, "hello", "body", 1000, 2000};
    player.mailCache.Apply(Record(Common::MailAddTask(cached, Common::MailInfo::kEmpty)), kPlayerId, commands);

    // "키 : 값" 다음 ", " 또는 줄 끝까지.
    const auto valueOf = [](const std::string& line, const std::string_view key) {
        const auto start = line.find(std::format("{} : ", key));
        if (start == std::string::npos)
        {
            return std::string{};
        }
        const auto from = start + key.size() + 3;
        const auto end = line.find(", ", from);
        return line.substr(from, end == std::string::npos ? std::string::npos : end - from);
    };

    const auto check = [&](const Common::MailInfo& prev, const std::string_view what)
    {
        const auto line = RejectLine(
            player,
            Common::Z2WUnitOfWorkStream{.requestId = 53,
                                        .tasks = {Record(Common::MailDelTask(Common::MailInfo::kEmpty, prev))}});
        EXPECT_NE(line.find("Reason : Mismatch"), std::string::npos) << what << ": " << line;
        const auto prevText = valueOf(line, "Prev");
        const auto cachedText = valueOf(line, "Cached");
        ASSERT_FALSE(prevText.empty()) << line;
        EXPECT_NE(prevText, cachedText) << what << ": " << line;
        EXPECT_EQ(line.find(prev.title), std::string::npos) << "제목 원문은 싣지 않는다: " << line;
        EXPECT_EQ(line.find(cached.title), std::string::npos) << "제목 원문은 싣지 않는다: " << line;
    };

    check(Common::MailInfo{Common::MailId{13}, "world", "body", 1000, 2000}, "제목만 다름(같은 길이)");
    check(Common::MailInfo{Common::MailId{13}, "hello", "BODY", 1000, 2000}, "본문만 다름(같은 길이)");
}
