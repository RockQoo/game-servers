#include <gtest/gtest.h>

#include "World/CurrencyCache.h"
#include "World/MailCache.h"

#include "Server/Common/Src/CurrencyType.h"
#include "Server/Common/Src/TaskKind.h"
#include "Server/Core/Src/Db/DbConnection.h"
#include "Server/Core/Src/Packet/ByteWriter.h"

// 우편 구매의 DB 쪽 트랜잭션.
//
// 존에서 우편 구매가 성공하면 태스크 두 개(우편 추가, 골드 변경)가 한 스트림으로 World 에 온다. World 는 캐시에
// 반영하면서 같은 변경을 SP 두 개(usp_mails_upsert, usp_currencies_upsert)로 적고, 그 목록을 **트랜잭션 하나**로
// 실행한다. 여기서는 존이 보내는 것과 같은 바이트로 태스크를 만들어 World 캐시의 Apply 에 넣고, 나온 SP 목록을 실제
// game_db 에 실행해 본다. DB 에 붙지 못하면 건너뛴다.
//
// DB 쪽 실패는 재화 행의 CHECK(amount >= 0)로 만든다. 존은 음수 잔액을 보내지 않으므로 실제로는 "존과 DB 가
// 어긋난 경우"를 흉내 내는 것이다 -- 그때도 우편만 들어가고 골드는 안 바뀐 반쪽 상태가 남으면 안 된다.
namespace
{
    constexpr std::string_view kDefaultConnectionString =
        "Driver={ODBC Driver 17 for SQL Server};Server=127.0.0.1,1433;Database=game_db;"
        "UID=game_db;PWD=0000;TrustServerCertificate=yes;";

    // 테스트 전용 계정. 처음 돌 때 한 번 만들어지고 이후로는 같은 행을 쓴다.
    constexpr std::string_view kTestPlayerName = "wt_mail_buy";
    constexpr int64_t kRequestedPlayerId = 9'000'000'000'000'000'777;
    constexpr int64_t kStartGold = 1000;
    constexpr int64_t kPriceGold = 100;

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

    [[nodiscard]] int64_t NowUt()
    {
        return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch())
            .count();
    }

    // 실행마다 다른 우편 id. 실제로는 존이 RUID 로 발급한다.
    [[nodiscard]] Common::MailId NewMailId()
    {
        static std::atomic<int64_t> s_sequence{0};
        const auto base = std::chrono::duration_cast<std::chrono::microseconds>(
                              std::chrono::system_clock::now().time_since_epoch())
                              .count();
        return Common::MailId{base * 16 + (s_sequence.fetch_add(1) % 16)};
    }

    // 존의 ZoneUnitOfWork::MakeTaskRecords 와 같은 길(태스크 타입 + Common::MakeTaskRecord)로 만든 태스크 기록.
    [[nodiscard]] Common::TaskRecord MailAddedRecord(const Common::MailId mailId)
    {
        return Common::MakeTaskRecord(Common::MailAddTask(Common::MailInfo{mailId, "산 우편", "본문", NowUt(), NowUt() + 3600},
                                                          Common::MailInfo::kEmpty)).value();
    }

    [[nodiscard]] Common::TaskRecord GoldRecord(const int64_t newValue, const int64_t prevValue)
    {
        return Common::MakeTaskRecord(Common::CurrencyUpdateTask(Common::CurrencyInfo{Common::ECurrencyType::Gold, newValue},
                                                                 Common::CurrencyInfo{Common::ECurrencyType::Gold, prevValue})).value();
    }

    class MailPurchaseDbTest : public ::testing::Test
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
                                                {s_playerId.Value(), static_cast<uint8_t>(Common::ECurrencyType::Gold),
                                                 kStartGold}},
                                false, nullptr);
            Load();
        }

        void TearDown() override
        {
            // 이번 실행이 남긴 우편을 지운다(행은 남기고 삭제 시각만 적는 SP 다).
            for (const auto mailId : _createdMailIds)
            {
                _connection.Execute(Core::DbCommand{"dbo.usp_mails_delete", {mailId.Value(), NowUt()}}, false, nullptr);
            }
        }

        // 로그인 적재와 같은 SP 로 DB 상태를 다시 읽어 World 캐시를 채운다.
        void Load()
        {
            _connection.Execute(Core::DbCommand{"dbo.usp_players_load", {s_playerId.Value()}}, false, &_loaded);
            ASSERT_TRUE(_mailCache.LoadFrom(Core::SetAt(_loaded, 0)));
            ASSERT_TRUE(_currencyCache.LoadFrom(Core::SetAt(_loaded, 1)));
        }

        [[nodiscard]] bool HasMail(const Common::MailId mailId) const
        {
            return std::ranges::any_of(Core::SetAt(_loaded, 0),
                                       [&](const Core::DbRow& row) { return Core::GetInt64(row, 0) == mailId.Value(); });
        }

        [[nodiscard]] int64_t Gold() const
        {
            const auto& rows = Core::SetAt(_loaded, 1);
            const auto it = std::ranges::find_if(rows, [](const Core::DbRow& row) {
                return Core::GetInt64(row, 0) == static_cast<int64_t>(Common::ECurrencyType::Gold);
            });
            return it != rows.end() ? Core::GetInt64(*it, 1).value_or(-1) : -1;
        }

        // 존이 보낸 우편 구매 스트림 하나를 World 캐시에 반영하고, 그 결과로 나온 SP 목록을 돌려준다.
        [[nodiscard]] std::vector<Core::DbCommand> ApplyPurchase(const Common::MailId mailId, const int64_t newGold)
        {
            _createdMailIds.push_back(mailId);
            const auto mailRecord = MailAddedRecord(mailId);
            const auto goldRecord = GoldRecord(newGold, kStartGold);
            EXPECT_EQ(_mailCache.Verify(mailRecord), Common::ETaskVerifyResult::Ok);
            EXPECT_EQ(_currencyCache.Verify(goldRecord), Common::ETaskVerifyResult::Ok) << "Prev 가 캐시(=DB)의 잔액과 같다";

            std::vector<Core::DbCommand> commands;
            _mailCache.Apply(mailRecord, s_playerId, commands);
            _currencyCache.Apply(goldRecord, s_playerId, commands);
            EXPECT_EQ(commands.size(), 2u);
            return commands;
        }

        static inline Common::PlayerId s_playerId{};
        Core::DbConnection _connection{ConnectionString()};
        Core::DbResult _loaded;
        MailCache _mailCache;
        CurrencyCache _currencyCache;
        std::vector<Common::MailId> _createdMailIds;
    };

    TEST_F(MailPurchaseDbTest, PurchaseCommitsMailAndGoldTogether)
    {
        const auto mailId = NewMailId();
        _connection.Execute(ApplyPurchase(mailId, kStartGold - kPriceGold), true, nullptr);

        Load();
        EXPECT_TRUE(HasMail(mailId));
        EXPECT_EQ(Gold(), kStartGold - kPriceGold);
    }

    TEST_F(MailPurchaseDbTest, GoldFailureRollsBackTheMailInTheSameTransaction)
    {
        const auto mailId = NewMailId();
        const auto commands = ApplyPurchase(mailId, -1);

        EXPECT_THROW(_connection.Execute(commands, true, nullptr), std::runtime_error)
            << "재화 행의 CHECK 에 걸려 실패한다";

        Load();
        EXPECT_FALSE(HasMail(mailId)) << "먼저 실행된 우편 INSERT 도 같이 되돌려진다";
        EXPECT_EQ(Gold(), kStartGold);
    }

    TEST_F(MailPurchaseDbTest, WithoutTransactionTheMailWouldBeLeftAlone)
    {
        // 트랜잭션으로 묶지 않으면 어떻게 되는지 보여 주는 대조군. 우편만 들어가고 골드는 그대로인 반쪽 상태가 남는다
        // -- World 가 UnitOfWork 하나를 트랜잭션 하나로 실행하는 이유다.
        const auto mailId = NewMailId();
        const auto commands = ApplyPurchase(mailId, -1);

        EXPECT_THROW(_connection.Execute(commands, false, nullptr), Core::DbProcedureException);

        Load();
        EXPECT_TRUE(HasMail(mailId));
        EXPECT_EQ(Gold(), kStartGold);
    }
}
