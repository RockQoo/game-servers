#include <gtest/gtest.h>

#include "World/CurrencyCache.h"
#include "World/ItemCache.h"

#include "Server/Common/Src/CurrencyType.h"
#include "Server/Common/Src/ItemInfo.h"
#include "Server/Common/Src/TaskKind.h"
#include "Server/Core/Src/Db/DbConnection.h"
#include "Server/Core/Src/Packet/ByteWriter.h"

// 룻 줍기의 DB 쪽.
//
// 존에서 줍기가 성공하면 골드는 재화 태스크, 아이템은 **처음이면 새 묶음 태스크(itemId 발급), 다음부터는 개수 변경
// 태스크**로 World 에 온다. 여기서는 존이 보내는 것과 같은 바이트로 태스크를 만들어 World 캐시(Verify -> Apply)에 넣고,
// 나온 SP 를 실제 game_db 에 실행한 뒤 로그인 적재 SP(usp_players_load)로 다시 읽어 본다. DB 에 붙지 못하면 건너뛴다.
//
// 테스트 전용 계정 wt_loot 만 쓴다. 아이템을 지우는 SP 가 아직 없어 실행마다 묶음 행이 하나씩 남는다(테스트는 자기가
// 만든 itemId 행만 본다).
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

    // 실행마다 다른 묶음 id. 실제로는 존이 RUID 로 발급한다.
    [[nodiscard]] Common::ItemId NewItemId()
    {
        const auto base = std::chrono::duration_cast<std::chrono::microseconds>(
                              std::chrono::system_clock::now().time_since_epoch())
                              .count();
        return Common::ItemId{base * 16};
    }

    // 존의 ZoneUnitOfWork::MakeTaskRecords 와 같은 길(태스크 타입 + Common::MakeTaskRecord)로 만든 태스크 기록.
    [[nodiscard]] Common::TaskRecord ItemAddedRecord(const Common::ItemInfo& info)
    {
        return Common::MakeTaskRecord(Common::ItemAddTask(info, Common::ItemInfo::kEmpty)).value();
    }

    [[nodiscard]] Common::TaskRecord ItemCountRecord(const Common::ItemId itemId, const EItemType itemType,
                                                     const int32_t newCount, const int32_t prevCount)
    {
        return Common::MakeTaskRecord(Common::ItemCountTask(Common::ItemInfo{itemId, itemType, newCount},
                                                            Common::ItemInfo{itemId, itemType, prevCount})).value();
    }

    [[nodiscard]] Common::TaskRecord GoldRecord(const int64_t newValue, const int64_t prevValue)
    {
        return Common::MakeTaskRecord(Common::CurrencyUpdateTask(Common::CurrencyInfo{ECurrencyType::Gold, newValue},
                                                                 Common::CurrencyInfo{ECurrencyType::Gold, prevValue})).value();
    }

    class LootPickupDbTest : public ::testing::Test
    {
    protected:
        static void SetUpTestSuite()
        {
            try
            {
                Core::DbConnection connection(ConnectionString());
                Core::DbResult result;
                connection.Execute(Core::DbCommand{"dbo.usp_players_upsert",
                                                   {kRequestedPlayerId, std::string(kTestPlayerName), std::string("-"), uint8_t{1}}},
                                   false, &result);
                s_playerId = Common::PlayerId{Core::GetInt64(*Core::FirstRow(result), 0).value_or(0)};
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
            _connection.Execute(Core::DbCommand{"dbo.usp_currencies_upsert",
                                                {s_playerId.Value(), static_cast<uint8_t>(ECurrencyType::Gold), int64_t{0}}},
                                false, nullptr);
            Load();
        }

        // 로그인 적재와 같은 SP 로 다시 읽어 World 캐시를 채운다(③ 가방 집합까지).
        void Load()
        {
            _connection.Execute(Core::DbCommand{"dbo.usp_players_load", {s_playerId.Value()}}, false, &_loaded);
            ASSERT_GE(_loaded.size(), 3u) << "usp_players_load 가 가방 집합(③)을 돌려줘야 한다 -- Src/Server/Sql/setup-db.ps1 을 다시 돌렸나";
            ASSERT_TRUE(_currencyCache.LoadFrom(Core::SetAt(_loaded, 1)));
            ASSERT_TRUE(_itemCache.LoadFrom(Core::SetAt(_loaded, 2)));
        }

        // 존이 보낸 스트림 하나를 World 처럼 처리한다: 전부 Verify 를 통과해야 Apply, 나온 SP 를 트랜잭션 하나로 실행.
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
        Core::DbResult _loaded;
        CurrencyCache _currencyCache;
        ItemCache _itemCache;
    };

    TEST_F(LootPickupDbTest, FirstPickupMakesARowThenLaterPickupsOnlyRaiseItsCount)
    {
        const Common::ItemInfo stack{NewItemId(), EItemType::Fur, 1};
        const auto rowsBefore = _itemCache.Count();

        // 1) 골드 6 + 털 1개(새 묶음)
        ApplyStream({GoldRecord(6, 0), ItemAddedRecord(stack)});
        // 2) 털 1개 더(같은 묶음의 개수만)
        ApplyStream({ItemCountRecord(stack.itemId, EItemType::Fur, 2, 1)});

        Load();
        EXPECT_EQ(_itemCache.Count(), rowsBefore + 1) << "두 번 주워도 행은 하나";
        const auto* saved = _itemCache.Find(stack.itemId);
        ASSERT_NE(saved, nullptr);
        EXPECT_EQ(saved->itemType, EItemType::Fur);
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

    // 한 스트림에 재화·새 묶음·있던 묶음 개수가 같이 와도 트랜잭션 하나로 함께 쓴다. 처치 즉시 지급은 이제 룻 하나 = 스트림 하나로
    // 오지만(Docs/farming.html, 리뷰 R2·C1-02) 줍기와 같은 태스크 바이트라 World 는 구분하지 않고, 여러 태스크 스트림도 그대로 받는다.
    TEST_F(LootPickupDbTest, GoldAndItemTasksInOneStreamAreWrittenInOneTransaction)
    {
        const Common::ItemInfo owned{NewItemId(), EItemType::Fur, 1};
        ApplyStream({ItemAddedRecord(owned)});
        const Common::ItemInfo fresh{Common::ItemId{owned.itemId.Value() + 1},EItemType::Claw, 1};

        ApplyStream({GoldRecord(9, 0),
                     ItemAddedRecord(fresh),
                     ItemCountRecord(owned.itemId, EItemType::Fur, 2, 1)});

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
        const Common::ItemInfo stack{NewItemId(), EItemType::Claw, 3};
        ApplyStream({ItemAddedRecord(stack)});

        EXPECT_EQ(_itemCache.Verify(ItemAddedRecord(stack)), Common::ETaskVerifyResult::Mismatch) << "같은 itemId 를 또 만들 수 없다";
        EXPECT_EQ(_itemCache.Verify(ItemCountRecord(stack.itemId, EItemType::Claw, 5, 4)), Common::ETaskVerifyResult::Mismatch)
            << "이전 개수가 캐시와 다르면 어긋난 스트림이다";
        EXPECT_EQ(_itemCache.Verify(ItemCountRecord(NewItemId(), EItemType::Claw, 2, 1)), Common::ETaskVerifyResult::Mismatch)
            << "없는 묶음의 개수는 바꿀 수 없다";
        EXPECT_EQ(_itemCache.Verify(ItemCountRecord(stack.itemId, EItemType::Claw, 4, 3)), Common::ETaskVerifyResult::Ok) << "맞는 이전 개수면 통과";
        EXPECT_EQ(_itemCache.Verify(Common::MakeTaskRecord(Common::ItemCountTask(
            Common::ItemInfo{stack.itemId, EItemType::Claw, 4}, Common::ItemInfo{NewItemId(), EItemType::Claw, 3})).value()), Common::ETaskVerifyResult::Mismatch)
            << "New·Prev 가 다른 묶음이면 어긋난 것이다";
    }
}
