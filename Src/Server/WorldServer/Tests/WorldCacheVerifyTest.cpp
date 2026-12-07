#include <gtest/gtest.h>

#include "World/CurrencyCache.h"
#include "World/ItemCache.h"
#include "World/LevelCache.h"
#include "World/MailCache.h"
#include "World/PlayerInfo.h"

#include "Server/Common/Src/CurrencyType.h"
#include "Server/Common/Src/ItemInfo.h"
#include "Server/Common/Src/LevelInfo.h"
#include "Server/Common/Src/MailInfo.h"
#include "Server/Common/Src/TaskKind.h"

// World 캐시 Verify 의 거절 조건과 이유(리뷰 C1-01·C1-02, 3차 리뷰 C1-02·C1-04). DB 없이 돈다 -- 캐시는 기본 상태에서 시작하고,
// 필요한 우편·묶음은 Apply 로 넣는다(Apply 가 채운 DB 명령은 실행하지 않고 버린다). 태스크 기록은 존과 같은 길(태스크 타입 +
// Common::MakeTaskRecord)로 만든다. 거절은 이유까지 본다: 본문을 못 읽음 Malformed, 모르는 세부 종류 UnknownKind, 캐시와 어긋남 Mismatch.
namespace
{
    using Common::ETaskVerifyResult;

    constexpr Common::PlayerId kPlayerId{7};

    // 존과 같은 길로 만든 태스크 기록. 여기 쓰는 값은 모두 상한 안이라 쓰기가 실패하지 않는다.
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

    // 우편 하나가 든 캐시. 존이 보낸 MailAdd 를 반영해 채운다.
    [[nodiscard]] MailCache CacheWith(const Common::MailInfo& mail)
    {
        MailCache cache;
        std::vector<Core::DbCommand> commands;
        cache.Apply(Record(Common::MailAddTask(mail, Common::MailInfo::kEmpty)), kPlayerId, commands);
        return cache;
    }

    // 묶음 하나가 든 캐시. 존이 보낸 ItemAdd 를 반영해 채운다(CacheWith 와 같은 방식).
    [[nodiscard]] ItemCache ItemCacheWith(const Common::ItemInfo& item)
    {
        ItemCache cache;
        std::vector<Core::DbCommand> commands;
        cache.Apply(Record(Common::ItemAddTask(item, Common::ItemInfo::kEmpty)), kPlayerId, commands);
        return cache;
    }

    // 같은 카테고리 안의 이 빌드가 모르는 세부 종류로 바꾼 기록. 카테고리로 그 캐시에 오지만 세부 종류는 없다.
    template <typename TSubTask>
    [[nodiscard]] Common::TaskRecord WithKind(Common::TaskRecord record, const Common::ETaskCategory category, const TSubTask subTask)
    {
        record.kind = Common::MakeTaskKind(category, subTask);
        return record;
    }
}

// 재화: New·Prev 의 종류가 다르면 거절한다(Prev 잔액이 캐시와 같아도).
TEST(WorldCacheVerifyTest, CurrencyRejectsDifferentTypes)
{
    const CurrencyCache cache;
    EXPECT_EQ(cache.Verify(GoldRecord(10, 0)), ETaskVerifyResult::Ok) << "캐시에 없는 종류는 0 으로 본다(첫 획득)";
    EXPECT_EQ(cache.Verify(GoldRecord(10, 5)), ETaskVerifyResult::Mismatch) << "Prev 잔액이 캐시와 다름";

    const auto mixed = Record(Common::CurrencyUpdateTask(
        Common::CurrencyInfo{ECurrencyType::Gold, 10}, Common::CurrencyInfo{static_cast<ECurrencyType>(2), 0}));
    EXPECT_EQ(cache.Verify(mixed), ETaskVerifyResult::Mismatch);
}

// 본문 읽기 실패(모자람, 남는 바이트)는 Malformed, 모르는 세부 종류는 UnknownKind 다 -- 상태 갈림(Mismatch)으로 섞이지 않는다.
TEST(WorldCacheVerifyTest, RejectsMalformedBodyAndUnknownKindWithTheirReason)
{
    const CurrencyCache cache;
    auto trailing = GoldRecord(10, 0);
    trailing.payload.push_back(byte{0});
    EXPECT_EQ(cache.Verify(trailing), ETaskVerifyResult::Malformed) << "남는 바이트";

    auto shortRecord = GoldRecord(10, 0);
    shortRecord.payload.pop_back();
    EXPECT_EQ(cache.Verify(shortRecord), ETaskVerifyResult::Malformed) << "모자란 바이트";

    EXPECT_EQ(cache.Verify(WithKind(GoldRecord(10, 0), Common::ETaskCategory::Currency, static_cast<Common::ECurrencyTask>(2))),
              ETaskVerifyResult::UnknownKind) << "재화의 모르는 세부 종류";

    const LevelCache levelCache;
    const auto level = Record(Common::LevelUpdateTask(Common::LevelInfo{.level = 1, .exp = 5}, Common::kStartLevel));
    EXPECT_EQ(levelCache.Verify(WithKind(level, Common::ETaskCategory::Level, static_cast<Common::ELevelTask>(2))),
              ETaskVerifyResult::UnknownKind) << "레벨의 모르는 세부 종류";

    const MailCache mailCache;
    const auto mail = Record(Common::MailAddTask(SampleMail(11), Common::MailInfo::kEmpty));
    EXPECT_EQ(mailCache.Verify(WithKind(mail, Common::ETaskCategory::Mail, static_cast<Common::EMailTask>(3))),
              ETaskVerifyResult::UnknownKind) << "우편의 모르는 세부 종류";

    const ItemCache itemCache;
    const auto item = Record(Common::ItemAddTask(Common::ItemInfo{Common::ItemId{31}, EItemType::Fur, 3}, Common::ItemInfo::kEmpty));
    EXPECT_EQ(itemCache.Verify(WithKind(item, Common::ETaskCategory::Item, static_cast<Common::EItemTask>(3))),
              ETaskVerifyResult::UnknownKind) << "아이템의 모르는 세부 종류";
}

// 우편 추가: Prev 는 빈 값이어야 하고, 새 우편의 mailId 가 캐시에 이미 있으면 안 된다(3차 리뷰 C1-04).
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

// 우편 삭제: New 는 빈 값이어야 한다(리뷰 C1-02 -- 추가의 Prev·새 묶음의 Prev 와 같은 규칙).
TEST(WorldCacheVerifyTest, MailDelRejectsNonEmptyNew)
{
    const auto mail = SampleMail(12);
    const auto cache = CacheWith(mail);
    EXPECT_EQ(cache.Verify(Record(Common::MailDelTask(Common::MailInfo::kEmpty, mail))), ETaskVerifyResult::Ok);
    EXPECT_EQ(cache.Verify(Record(Common::MailDelTask(mail, mail))), ETaskVerifyResult::Mismatch);
}

// 우편 삭제: Prev 는 캐시의 그 우편과 통째로 같아야 한다(재리뷰 C1-03 -- 같은 id 라도 제목·본문·시각이 다르면 존과 어긋난 것이다).
TEST(WorldCacheVerifyTest, MailDelRejectsPrevDifferentFromCache)
{
    const auto mail = SampleMail(12);
    const auto cache = CacheWith(mail);

    auto otherTitle = mail;
    otherTitle.title = "other";
    EXPECT_EQ(cache.Verify(Record(Common::MailDelTask(Common::MailInfo::kEmpty, otherTitle))), ETaskVerifyResult::Mismatch) << "제목이 다름";

    auto otherEnd = mail;
    otherEnd.endUt += 1;
    EXPECT_EQ(cache.Verify(Record(Common::MailDelTask(Common::MailInfo::kEmpty, otherEnd))), ETaskVerifyResult::Mismatch) << "만료 시각이 다름";

    EXPECT_EQ(cache.Verify(Record(Common::MailDelTask(Common::MailInfo::kEmpty, SampleMail(99)))), ETaskVerifyResult::Mismatch)
        << "캐시에 없는 우편";
}

// 새 묶음: Prev 는 빈 값이어야 하고(재리뷰 C1-02), 새 묶음의 itemId 가 캐시에 이미 있으면 안 된다(3차 리뷰 C1-04).
TEST(WorldCacheVerifyTest, ItemAddRejectsNonEmptyPrevAndExistingId)
{
    const ItemCache cache;
    const Common::ItemInfo stack{Common::ItemId{31}, EItemType::Fur, 3};
    EXPECT_EQ(cache.Verify(Record(Common::ItemAddTask(stack, Common::ItemInfo::kEmpty))), ETaskVerifyResult::Ok);
    EXPECT_EQ(cache.Verify(Record(Common::ItemAddTask(stack, stack))), ETaskVerifyResult::Mismatch);

    const Common::ItemInfo held{Common::ItemId{32}, EItemType::Fur, 2};
    const auto withHeld = ItemCacheWith(held);
    EXPECT_EQ(withHeld.Verify(Record(Common::ItemAddTask(Common::ItemInfo{held.itemId, EItemType::Fur, 1}, Common::ItemInfo::kEmpty))),
              ETaskVerifyResult::Mismatch) << "이미 캐시에 있는 itemId 추가";
}

// 묶음 개수: New·Prev 는 같은 묶음(itemId·종류), Prev 의 종류·개수는 캐시와 같아야 한다(재리뷰 C1-02, 3차 리뷰 C1-04).
TEST(WorldCacheVerifyTest, ItemCountRejectsMismatch)
{
    const Common::ItemId itemId{32};
    const auto cache = ItemCacheWith(Common::ItemInfo{itemId, EItemType::Fur, 2});
    EXPECT_EQ(cache.Verify(Record(Common::ItemCountTask(
        Common::ItemInfo{itemId, EItemType::Fur, 3}, Common::ItemInfo{itemId, EItemType::Fur, 2}))), ETaskVerifyResult::Ok) << "맞는 개수 변경";

    EXPECT_EQ(cache.Verify(Record(Common::ItemCountTask(
        Common::ItemInfo{itemId, EItemType::Fur, 3}, Common::ItemInfo{itemId, EItemType::Claw, 2}))), ETaskVerifyResult::Mismatch)
        << "New·Prev 종류가 다름";

    EXPECT_EQ(cache.Verify(Record(Common::ItemCountTask(
        Common::ItemInfo{itemId, EItemType::Claw, 3}, Common::ItemInfo{itemId, EItemType::Claw, 2}))), ETaskVerifyResult::Mismatch)
        << "Prev 종류가 캐시와 다름";

    EXPECT_EQ(cache.Verify(Record(Common::ItemCountTask(
        Common::ItemInfo{itemId, EItemType::Fur, 5}, Common::ItemInfo{itemId, EItemType::Fur, 3}))), ETaskVerifyResult::Mismatch)
        << "Prev 개수가 캐시와 다름";

    EXPECT_EQ(cache.Verify(Record(Common::ItemCountTask(
        Common::ItemInfo{Common::ItemId{33}, EItemType::Fur, 3}, Common::ItemInfo{itemId, EItemType::Fur, 2}))), ETaskVerifyResult::Mismatch)
        << "New·Prev itemId 가 다름";

    EXPECT_EQ(cache.Verify(Record(Common::ItemCountTask(
        Common::ItemInfo{Common::ItemId{99}, EItemType::Fur, 3}, Common::ItemInfo{Common::ItemId{99}, EItemType::Fur, 2}))),
              ETaskVerifyResult::Mismatch) << "캐시에 없는 묶음";
}

// 레벨: Prev 가 캐시와 다르면 거절한다(재리뷰 C1-02 -- 지금까지는 DB 테스트 PlayerLevelDbTest 에만 있었다).
TEST(WorldCacheVerifyTest, LevelRejectsPrevMismatch)
{
    const LevelCache cache;   // 시작 값(kStartLevel = 1레벨, 경험치 0)
    EXPECT_EQ(cache.Verify(Record(Common::LevelUpdateTask(
        Common::LevelInfo{.level = 1, .exp = 5}, Common::kStartLevel))), ETaskVerifyResult::Ok);
    EXPECT_EQ(cache.Verify(Record(Common::LevelUpdateTask(
        Common::LevelInfo{.level = 1, .exp = 9}, Common::LevelInfo{.level = 1, .exp = 5}))), ETaskVerifyResult::Mismatch) << "경험치가 다름";
    EXPECT_EQ(cache.Verify(Record(Common::LevelUpdateTask(
        Common::LevelInfo{.level = 3, .exp = 0}, Common::LevelInfo{.level = 2, .exp = 0}))), ETaskVerifyResult::Mismatch) << "레벨이 다름";
}

// 스트림 가운데 하나라도 어긋나면 PlayerInfo 가 스트림 전체를 버린다(앞의 맞는 태스크까지).
TEST(WorldCacheVerifyTest, PlayerInfoDropsWholeStreamOnOneBadTask)
{
    PlayerInfo player(Core::SessionId{1}, nullptr, std::chrono::steady_clock::time_point{});
    player.SetPlayerId(kPlayerId);

    Common::Z2WUnitOfWorkStream stream{.requestId = 1, .tasks = {GoldRecord(10, 0)}};
    EXPECT_TRUE(player.VerifyUnitOfWork(stream)) << "맞는 태스크만 있으면 통과";

    const auto mail = SampleMail(13);
    stream.tasks.push_back(Record(Common::MailAddTask(mail, mail)));
    EXPECT_FALSE(player.VerifyUnitOfWork(stream)) << "MailAdd 의 Prev 가 빈 값이 아님";

    auto trailing = GoldRecord(10, 0);
    trailing.payload.push_back(byte{0});
    stream.tasks = {GoldRecord(10, 0), trailing};
    EXPECT_FALSE(player.VerifyUnitOfWork(stream)) << "남는 바이트";

    auto unknownCategory = GoldRecord(10, 0);
    unknownCategory.kind = Common::MakeTaskKind(static_cast<Common::ETaskCategory>(99), Common::ECurrencyTask::Updated);
    stream.tasks = {GoldRecord(10, 0), unknownCategory};
    EXPECT_FALSE(player.VerifyUnitOfWork(stream)) << "모르는 카테고리";
}

// World Verify 거절은 버그 신호라(리뷰 C1-02, 2026-12-07 결정) 스트림을 버리는 Error 한 줄에 Reason 과 태스크 New·Prev·캐시 값이 같이 찍힌다.
// 로그는 콘솔(std::cout)로 나가므로 그 출력을 잡아 그 줄 하나를 본다.
namespace
{
    // stream 을 VerifyUnitOfWork 에 넣고 "스트림 전체를 버린다" 줄 하나를 돌려준다(없으면 빈 글).
    [[nodiscard]] std::string RejectLine(const PlayerInfo& player, const Common::Z2WUnitOfWorkStream& stream)
    {
        ::testing::internal::CaptureStdout();
        const bool accepted = player.VerifyUnitOfWork(stream);
        const auto output = ::testing::internal::GetCapturedStdout();
        EXPECT_FALSE(accepted);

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
    player.currencyCache.Apply(GoldRecord(250, 0), kPlayerId, commands);   // 캐시 골드 250

    // 재화: Prev 150 ≠ 캐시 250.
    {
        const auto line = RejectLine(player, Common::Z2WUnitOfWorkStream{.requestId = 41, .tasks = {GoldRecord(100, 150)}});
        ASSERT_FALSE(line.empty());
        EXPECT_NE(line.find("[ERROR]"), std::string::npos) << line;
        EXPECT_NE(line.find("RequestId : 41"), std::string::npos) << line;
        EXPECT_NE(line.find("Reason : Mismatch"), std::string::npos) << line;
        EXPECT_NE(line.find("New : type=1 amount=100"), std::string::npos) << line;
        EXPECT_NE(line.find("Prev : type=1 amount=150"), std::string::npos) << line;
        EXPECT_NE(line.find("Cached : type=1 amount=250"), std::string::npos) << line;
    }

    // 레벨: Prev 1레벨 경험치 5 ≠ 캐시 시작 값(1레벨 0).
    {
        const auto level = Record(Common::LevelUpdateTask(Common::LevelInfo{.level = 1, .exp = 9}, Common::LevelInfo{.level = 1, .exp = 5}));
        const auto line = RejectLine(player, Common::Z2WUnitOfWorkStream{.requestId = 42, .tasks = {level}});
        EXPECT_NE(line.find("Reason : Mismatch"), std::string::npos) << line;
        EXPECT_NE(line.find("Prev : level=1 exp=5"), std::string::npos) << line;
        EXPECT_NE(line.find("Cached : level=1 exp=0"), std::string::npos) << line;
    }

    // 묶음 개수: 캐시에 없는 묶음.
    {
        const auto count = Record(Common::ItemCountTask(Common::ItemInfo{Common::ItemId{99}, EItemType::Fur, 3},
                                                        Common::ItemInfo{Common::ItemId{99}, EItemType::Fur, 2}));
        const auto line = RejectLine(player, Common::Z2WUnitOfWorkStream{.requestId = 43, .tasks = {count}});
        EXPECT_NE(line.find("Reason : Mismatch"), std::string::npos) << line;
        EXPECT_NE(line.find(std::format("Prev : itemId=99 type={} count=2", std::to_underlying(EItemType::Fur))), std::string::npos) << line;
        EXPECT_NE(line.find("Cached : itemId=99 없음"), std::string::npos) << line;
    }

    // 우편 추가: Prev 가 빈 값이 아님(같은 우편). 제목·본문은 바이트 수와 짧은 해시만(원문 없음).
    {
        const auto mail = SampleMail(13);
        const auto line = RejectLine(player, Common::Z2WUnitOfWorkStream{.requestId = 44, .tasks = {Record(Common::MailAddTask(mail, mail))}});
        EXPECT_NE(line.find("Reason : Mismatch"), std::string::npos) << line;
        // 해시는 FNV-1a 32비트("title" = 9865b509, "body" = dbaa7975) -- 실행·빌드가 달라도 같은 값이다.
        EXPECT_NE(line.find("Prev : mailId=13 titleBytes=5 titleHash=9865b509 bodyBytes=4 bodyHash=dbaa7975 sendUt=1000 endUt=2000"), std::string::npos) << line;
        EXPECT_NE(line.find("Cached : mailId=13 없음"), std::string::npos) << line;
    }

    // 본문을 못 읽은 거절은 값 자리가 "-" 다(Reason 이 Malformed).
    {
        auto trailing = GoldRecord(10, 250);
        trailing.payload.push_back(byte{0});
        const auto line = RejectLine(player, Common::Z2WUnitOfWorkStream{.requestId = 45, .tasks = {trailing}});
        EXPECT_NE(line.find("Reason : Malformed"), std::string::npos) << line;
        EXPECT_NE(line.find("Prev : -"), std::string::npos) << line;
    }
}

// 리뷰 C1-05(2026-12-07 2번 작업): ItemAdd·MailDel 은 캐시의 "같은 자리"를 고르는 쪽이 다르다(ItemAdd = New 의 itemId, MailDel = Prev 의 mailId).
// 둘을 서로 바꿔 쓰면 Cached 자리가 달라지는 값으로 본다.
TEST(WorldCacheVerifyTest, RejectLogPicksTheSameSlotAsVerifyForItemAddAndMailDel)
{
    PlayerInfo player(Core::SessionId{1}, nullptr, std::chrono::steady_clock::time_point{});
    player.SetPlayerId(kPlayerId);
    std::vector<Core::DbCommand> commands;
    const Common::ItemInfo held{Common::ItemId{31}, EItemType::Fur, 3};
    player.itemCache.Apply(Record(Common::ItemAddTask(held, Common::ItemInfo::kEmpty)), kPlayerId, commands);   // 캐시에 묶음 31

    // ItemAdd: 캐시에 이미 있는 itemId 31 을 새 묶음으로 추가(Prev 는 빈 값). Cached 는 New 의 itemId 자리 -- 이미 있는 묶음이 찍힌다.
    {
        const auto add = Record(Common::ItemAddTask(Common::ItemInfo{held.itemId, EItemType::Fur, 1}, Common::ItemInfo::kEmpty));
        const auto line = RejectLine(player, Common::Z2WUnitOfWorkStream{.requestId = 51, .tasks = {add}});
        EXPECT_NE(line.find("Reason : Mismatch"), std::string::npos) << line;
        EXPECT_NE(line.find(std::format("New : itemId=31 type={} count=1", std::to_underlying(EItemType::Fur))), std::string::npos) << line;
        EXPECT_NE(line.find("Prev : 없음"), std::string::npos) << line;
        EXPECT_NE(line.find(std::format("Cached : itemId=31 type={} count=3", std::to_underlying(EItemType::Fur))), std::string::npos) << line;
    }

    // MailDel: 캐시에 없는 우편 77 을 지움(New 는 빈 값). Cached 는 Prev 의 mailId 자리 -- 없음이 찍힌다.
    {
        const auto del = Record(Common::MailDelTask(Common::MailInfo::kEmpty, SampleMail(77)));
        const auto line = RejectLine(player, Common::Z2WUnitOfWorkStream{.requestId = 52, .tasks = {del}});
        EXPECT_NE(line.find("Reason : Mismatch"), std::string::npos) << line;
        EXPECT_NE(line.find("New : 없음"), std::string::npos) << line;
        EXPECT_NE(line.find("Prev : mailId=77 "), std::string::npos) << line;
        EXPECT_NE(line.find("Cached : mailId=77 없음"), std::string::npos) << line;
    }
}

// 리뷰 C1-02(2026-12-07 2번 작업): 우편 삭제는 캐시 우편과 Prev 를 통째로 비교하므로 mailId·시각·길이는 같고 글만 다른 것도 Mismatch 다.
// 바이트 수만 적으면 Prev 와 Cached 가 같은 글로 찍혀 어느 쪽이 갈렸는지 못 본다 -- 두 자리가 다르게 찍혀야 한다(본문 원문은 싣지 않는다).
TEST(WorldCacheVerifyTest, RejectLogTellsMailsApartWhenOnlyTheTextDiffers)
{
    PlayerInfo player(Core::SessionId{1}, nullptr, std::chrono::steady_clock::time_point{});
    player.SetPlayerId(kPlayerId);
    std::vector<Core::DbCommand> commands;
    const Common::MailInfo cached{Common::MailId{13}, "hello", "body", 1000, 2000};
    player.mailCache.Apply(Record(Common::MailAddTask(cached, Common::MailInfo::kEmpty)), kPlayerId, commands);

    // "제목 : 값" 다음 ", " 또는 줄 끝까지.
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

    const auto check = [&](const Common::MailInfo& prev, const std::string_view what) {
        const auto line = RejectLine(player, Common::Z2WUnitOfWorkStream{.requestId = 53, .tasks = {Record(Common::MailDelTask(Common::MailInfo::kEmpty, prev))}});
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
