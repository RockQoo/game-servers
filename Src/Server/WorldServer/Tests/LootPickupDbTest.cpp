#include <gtest/gtest.h>

#include "World/CurrencyCache.h"
#include "World/ItemCache.h"

#include "Server/Common/Gen/Item.h"
#include "Server/Common/Src/ItemInfo.h"
#include "Server/Common/Src/TaskKind.h"
#include "Server/Core/Src/Db/DbConnection.h"
#include "Server/Core/Src/Packet/ByteWriter.h"

// 실제 game_db 에 붙는다(못 붙으면 건너뜀). 테스트 전용 계정 wt_loot 만 쓴다.
// 아이템을 지우는 SP 가 없어 실행마다 묶음 행이 남으므로 테스트는 자기가 만든 itemId 행만 본다.
namespace
{
    constexpr std::string_view kDefaultConnectionString =
        "Driver={ODBC Driver 17 for SQL Server};Server=127.0.0.1,1433;Database=game_db;"
        "UID=game_db;PWD=0000;TrustServerCertificate=yes;";

    constexpr std::string_view kTestPlayerName = "wt_loot";
    constexpr int64_t kRequestedPlayerId = 9'000'000'000'000'000'778;

    [[nodiscard]] std::string ConnectionString()
    {
        char* value = nullptr;
        size_t length = 0;
        if (_dupenv_s(&value, &length, "GAME_SERVERS_DB_CONN") == 0 && value != nullptr)
        {
            std::string result(value);
            std::free(value);
            return result;
        }
        return std::string(kDefaultConnectionString);
    }

    // 실행마다 남은 행과 겹치지 않게 시각으로 만든다(실제로는 존이 RUID 로 발급).
    [[nodiscard]] Common::ItemId NewItemId()
    {
        const auto base = std::chrono::duration_cast<std::chrono::microseconds>(
                              std::chrono::system_clock::now().time_since_epoch())
                              .count();
        return Common::ItemId{base * 16};
    }

    // 존의 ZoneUnitOfWork::MakeTaskRecords 와 같은 길로 만들어 존이 보내는 것과 같은 바이트다.
    [[nodiscard]] Common::TaskRecord ItemAddedRecord(const Common::ItemInfo& info)
    {
        return Common::MakeTaskRecord(Common::ItemAddTask(info, Common::ItemInfo::kEmpty)).value();
    }

    [[nodiscard]] Common::TaskRecord ItemCountRecord(const Common::ItemId itemId, const Common::ItemTemplateId itemType,
                                                     const int32_t newCount, const int32_t prevCount)
    {
        return Common::MakeTaskRecord(Common::ItemCountTask(Common::ItemInfo{itemId, itemType, newCount},
                                                            Common::ItemInfo{itemId, itemType, prevCount})).value();
    }

    [[nodiscard]] Common::TaskRecord GoldRecord(const int64_t newValue, const int64_t prevValue)
    {
        return Common::MakeTaskRecord(Common::CurrencyUpdateTask(Common::CurrencyInfo{ECurrencyType::Gold, newValue},
                                                                 Common::CurrencyInfo{ECurrencyType::Gold, prevValue}))
            .value();
    }

    class LootPickupDbTest : public ::testing::Test
    {
    protected:
        static void SetUpTestSuite()
        {
            try
            {
                Core::DbConnection connection(ConnectionString());
                Core::DbResult resultSets;
                connection.Execute(
                    Core::DbCommand{"dbo.usp_players_upsert",
                                    {kRequestedPlayerId, std::string(kTestPlayerName), std::string("-"), uint8_t{1}}},
                    false, &resultSets);
                s_playerId = Common::PlayerId{Core::GetInt64(*Core::FirstRow(resultSets), 0).value_or(0)};
            }
            catch (const std::exception&)
            {
                s_playerId = Common::PlayerId{};
            }
        }

        void SetUp() override
        {
            if (s_playerId.Value() == 0)
            {
                GTEST_SKIP() << "DB 에 연결하지 못해 건너뛴다(GAME_SERVERS_DB_CONN 또는 로컬 game_db)";
            }
            _connection.Execute(
                Core::DbCommand{"dbo.usp_currencies_upsert",
                                {s_playerId.Value(), static_cast<uint8_t>(ECurrencyType::Gold), int64_t{0}}},
                false, nullptr);
            Load();
        }

        void Load()
        {
            _connection.Execute(Core::DbCommand{"dbo.usp_players_load", {s_playerId.Value()}}, false,
                                &_loadedResultSets);
            ASSERT_GE(_loadedResultSets.size(), 3u)
                << "usp_players_load 가 가방 집합(③)을 돌려줘야 한다 -- Src/Server/Sql/setup-db.ps1 을 다시 돌렸나";
            ASSERT_TRUE(_currencyCache.TryLoadFrom(Core::SetAt(_loadedResultSets, 1)));
            ASSERT_TRUE(_itemCache.TryLoadFrom(Core::SetAt(_loadedResultSets, 2)));
        }

        void ApplyStream(const std::vector<Common::TaskRecord>& tasks)
        {
            for (const auto& task : tasks)
            {
                const auto verified = Common::CategoryOf(task.kind) == Common::ETaskCategory::Item
                    ? _itemCache.Verify(task)
                    : _currencyCache.Verify(task);
                ASSERT_EQ(verified, Common::ETaskVerifyResult::Ok) << "TaskKind " << task.kind;
            }

            std::vector<Core::DbCommand> commands;
            for (const auto& task : tasks)
            {
                if (Common::CategoryOf(task.kind) == Common::ETaskCategory::Item)
                {
                    _itemCache.Apply(task, s_playerId, commands);
                }
                else
                {
                    _currencyCache.Apply(task, s_playerId, commands);
                }
            }
            _connection.Execute(commands, true, nullptr);
        }

        static inline Common::PlayerId s_playerId{};
        Core::DbConnection _connection{ConnectionString()};
        Core::DbResult _loadedResultSets;
        CurrencyCache _currencyCache;
        ItemCache _itemCache;
    };

    TEST_F(LootPickupDbTest, FirstPickupMakesARowThenLaterPickupsOnlyRaiseItsCount)
    {
        const Common::ItemInfo stack{NewItemId(), Common::ItemTemplateId{2}, 1};
        const auto rowsBefore = _itemCache.Count();

        ApplyStream({GoldRecord(6, 0), ItemAddedRecord(stack)});
        ApplyStream({ItemCountRecord(stack.itemId, Common::ItemTemplateId{2}, 2, 1)});

        Load();
        EXPECT_EQ(_itemCache.Count(), rowsBefore + 1) << "두 번 주워도 행은 하나";
        const auto* saved = _itemCache.Find(stack.itemId);
        ASSERT_NE(saved, nullptr);
        EXPECT_EQ(saved->templateId, Common::ItemTemplateId{2});
        EXPECT_EQ(saved->count, 2);

        Common::W2ZEnterZone enter;
        _currencyCache.OutEnterZone(enter);
        ASSERT_EQ(enter.currencies.size(), 1u);
        EXPECT_EQ(enter.currencies[0].amount, 6) << "다음 입장에 골드가 실려 간다";
        _itemCache.OutEnterZone(enter);
        EXPECT_TRUE(std::ranges::any_of(enter.items, [&](const Common::ItemInfo& info) {
            return info.itemId == stack.itemId && info.count == 2;
        })) << "다음 입장에 묶음이 실려 간다";
    }

    // 처치 즉시 지급은 룻 하나 = 스트림 하나로 오지만, World 는 줍기와 구분하지 않고 여러 태스크 스트림도 그대로 받는다.
    TEST_F(LootPickupDbTest, GoldAndItemTasksInOneStreamAreWrittenInOneTransaction)
    {
        const Common::ItemInfo owned{NewItemId(), Common::ItemTemplateId{2}, 1};
        ApplyStream({ItemAddedRecord(owned)});
        const Common::ItemInfo fresh{Common::ItemId{owned.itemId.Value() + 1},Common::ItemTemplateId{3}, 1};

        ApplyStream({GoldRecord(9, 0),
                     ItemAddedRecord(fresh),
                     ItemCountRecord(owned.itemId, Common::ItemTemplateId{2}, 2, 1)});

        Load();
        ASSERT_NE(_itemCache.Find(owned.itemId), nullptr);
        EXPECT_EQ(_itemCache.Find(owned.itemId)->count, 2);
        ASSERT_NE(_itemCache.Find(fresh.itemId), nullptr);
        EXPECT_EQ(_itemCache.Find(fresh.itemId)->count, 1);
        Common::W2ZEnterZone enter;
        _currencyCache.OutEnterZone(enter);
        ASSERT_EQ(enter.currencies.size(), 1u);
        EXPECT_EQ(enter.currencies[0].amount, 9);
    }

    TEST_F(LootPickupDbTest, StaleCountOrDuplicateStackIsRejectedBeforeAnyWrite)
    {
        const Common::ItemInfo stack{NewItemId(), Common::ItemTemplateId{3}, 3};
        ApplyStream({ItemAddedRecord(stack)});

        EXPECT_EQ(_itemCache.Verify(ItemAddedRecord(stack)), Common::ETaskVerifyResult::Mismatch)
            << "같은 itemId 를 또 만들 수 없다";
        EXPECT_EQ(_itemCache.Verify(ItemCountRecord(stack.itemId, Common::ItemTemplateId{3}, 5, 4)),
                  Common::ETaskVerifyResult::Mismatch) << "이전 개수가 캐시와 다르면 어긋난 스트림이다";
        EXPECT_EQ(_itemCache.Verify(ItemCountRecord(NewItemId(), Common::ItemTemplateId{3}, 2, 1)),
                  Common::ETaskVerifyResult::Mismatch) << "없는 묶음의 개수는 바꿀 수 없다";
        EXPECT_EQ(_itemCache.Verify(ItemCountRecord(stack.itemId, Common::ItemTemplateId{3}, 4, 3)),
                  Common::ETaskVerifyResult::Ok) << "맞는 이전 개수면 통과";
        EXPECT_EQ(
            _itemCache.Verify(Common::MakeTaskRecord(
                                  Common::ItemCountTask(Common::ItemInfo{stack.itemId, Common::ItemTemplateId{3}, 4},
                                                        Common::ItemInfo{NewItemId(), Common::ItemTemplateId{3}, 3}))
                                  .value()),
            Common::ETaskVerifyResult::Mismatch) << "New·Prev 가 다른 묶음이면 어긋난 것이다";
    }
}
