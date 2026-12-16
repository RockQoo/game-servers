#include <gtest/gtest.h>

#include "World/CurrencyCache.h"
#include "World/ItemCache.h"

#include "Server/Common/Gen/Item.h"
#include "Server/Common/Src/ItemInfo.h"
#include "Server/Common/Src/TaskKind.h"
#include "Server/Core/Src/Db/DbConnection.h"
#include "Server/Core/Src/Db/DbException.h"
#include "Server/Core/Src/Packet/ByteWriter.h"

// 실제 game_db 에 붙는다(못 붙으면 건너뜀). 테스트 전용 계정 wt_shop 만 쓴다. 상점에서 사고 팔아 묶음이 지워지는 길(ItemDel)을 본다.
// 지운 묶음도 행은 남으므로(소프트 삭제) 테스트는 자기가 만든 itemId 행만 본다.
namespace
{
    constexpr std::string_view kDefaultConnectionString =
        "Driver={ODBC Driver 17 for SQL Server};Server=127.0.0.1,1433;Database=game_db;"
        "UID=game_db;PWD=0000;TrustServerCertificate=yes;";

    constexpr std::string_view kTestPlayerName = "wt_shop";
    constexpr int64_t kRequestedPlayerId = 9'000'000'000'000'000'782;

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

    class ShopDbTest : public ::testing::Test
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

    [[nodiscard]] Common::TaskRecord ItemDelRecord(const Common::ItemInfo& removed)
    {
        return Common::MakeTaskRecord(Common::ItemDelTask(Common::ItemInfo::kEmpty, removed)).value();
    }

    // 존이 상점 요청 하나에 내는 태스크 묶음 그대로: 사기 = 묶음 추가 + 골드 감소, 팔기 = 개수 감소(또는 삭제) + 골드 증가.
    TEST_F(ShopDbTest, BuyThenSellEverythingSoftDeletesTheStackAndTheNextLoginDoesNotSeeIt)
    {
        ApplyStream({GoldRecord(100, 0)});
        const Common::ItemInfo potions{NewItemId(), Common::ItemTemplateId{4}, 3};
        ApplyStream({ItemAddedRecord(potions), GoldRecord(40, 100)});
        ApplyStream({ItemCountRecord(potions.itemId, Common::ItemTemplateId{4}, 1, 3), GoldRecord(50, 40)});
        ApplyStream(
            {ItemDelRecord(Common::ItemInfo{potions.itemId, Common::ItemTemplateId{4}, 1}), GoldRecord(55, 50)});
        EXPECT_EQ(_itemCache.Find(potions.itemId), nullptr) << "적용하면 캐시에서 바로 빠진다";

        Load();
        EXPECT_EQ(_itemCache.Find(potions.itemId), nullptr) << "지운 묶음은 적재(usp_players_load ③)에서 빠진다";
        Common::W2ZEnterZone enter;
        _currencyCache.OutEnterZone(enter);
        ASSERT_EQ(enter.currencies.size(), 1u);
        EXPECT_EQ(enter.currencies[0].amount, 55);

        EXPECT_THROW(_connection.Execute(Core::DbCommand{"dbo.usp_items_delete",
                                                         {potions.itemId.Value(), s_playerId.Value(), int64_t{1}}},
                                         false, nullptr),
                     Core::DbProcedureException) << "이미 지운 묶음을 또 지우면 영향 행 0 이라 SP 가 실패를 돌려준다";
    }

    TEST_F(ShopDbTest, DeletingAStackTheCacheDoesNotHoldIsRejectedBeforeAnyWrite)
    {
        const Common::ItemInfo stack{NewItemId(), Common::ItemTemplateId{5}, 2};
        ApplyStream({ItemAddedRecord(stack)});

        EXPECT_EQ(_itemCache.Verify(ItemDelRecord(Common::ItemInfo{stack.itemId, Common::ItemTemplateId{5}, 1})),
                  Common::ETaskVerifyResult::Mismatch) << "지울 때의 개수가 캐시와 다르면 어긋난 스트림이다";
        EXPECT_EQ(_itemCache.Verify(ItemDelRecord(Common::ItemInfo{NewItemId(), Common::ItemTemplateId{5}, 2})),
                  Common::ETaskVerifyResult::Mismatch) << "없는 묶음은 지울 수 없다";
        EXPECT_EQ(_itemCache.Verify(ItemDelRecord(stack)), Common::ETaskVerifyResult::Ok);
    }
}
