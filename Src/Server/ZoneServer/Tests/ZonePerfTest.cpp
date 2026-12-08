#include <gtest/gtest.h>

#include "TestClasses.h"
#include "TestPlayer.h"
#include "Player/Player.h"
#include "Unit/MoveComponent.h"
#include "Zone/Zone.h"
#include "Zone/ZonePerf.h"

#include "Server/Core/Src/Metrics/AllocCounters.h"
#include "Server/Core/Src/Network/SessionHolder.h"

// 값은 LogAndReset 이 남긴 줄(표준 출력)에서 읽는다 -- 줄 모양까지 같이 본다.
namespace
{
    using namespace std::chrono_literals;
    using Clock = CombatComponent::Clock;

    // [Perf] 줄은 Info 다. 테스트 main 은 경고 이상만 남기므로(TestMain.cpp) 줄을 읽는 동안만 Info 를 켠다.
    struct InfoLogGuard
    {
        InfoLogGuard() { Core::Logger::Instance().Initialize({}, Core::ELogLevel::Info); }
        ~InfoLogGuard() { Core::Logger::Instance().Initialize({}, Core::ELogLevel::Warning); }

        InfoLogGuard(const InfoLogGuard&) = delete;
        InfoLogGuard& operator=(const InfoLogGuard&) = delete;
        InfoLogGuard(InfoLogGuard&&) = delete;
        InfoLogGuard& operator=(InfoLogGuard&&) = delete;
    };

    [[nodiscard]] std::string Field(const std::string& line, const std::string& key)
    {
        const auto marker = key + " : ";
        const auto at = line.find(marker);
        if (at == std::string::npos)
        {
            return {};
        }
        const auto begin = at + marker.size();
        const auto end = line.find_first_of(",\r\n", begin);
        return line.substr(begin, end == std::string::npos ? std::string::npos : end - begin);
    }

    class ZonePerfTest : public ::testing::Test
    {
    protected:
        ZonePerfTest()
        {
            _zone.Perf().SetEnabled(true);
        }

        std::shared_ptr<Player> AddPlayer(const int64_t id, const float x, const float y)
        {
            auto player = TestSupport::MakePlayer(_worldLink, Core::SessionId{static_cast<uint64_t>(id)}, Common::PlayerId{id},
                                                  Common::ZoneId{1}, x, y, TestSupport::kTestClassSpec);
            _zone.Units().AddUnit(player);
            return player;
        }

        void Tick()
        {
            _zone.Tick(UnitTickContext{0, 0.05f, _now, &_zone});
            _now += 50ms;
        }

        [[nodiscard]] std::string LogLine(const std::chrono::nanoseconds elapsed = 1s, const int64_t bypasses = 0)
        {
            const InfoLogGuard info;
            testing::internal::CaptureStdout();
            _zone.Perf().LogAndReset(Common::ZoneId{1}, elapsed, bypasses);
            return testing::internal::GetCapturedStdout();
        }

        Core::SessionHolder _worldLink;
        Zone _zone{ZoneDef{Common::ZoneId{1}, 0.0f, 100.0f, 0.0f, 100.0f}, _worldLink};
        Clock::time_point _now{Clock::now()};
    };

    TEST_F(ZonePerfTest, MoveCountsNearRecipientsAndFarOnlyOnFarTicks)
    {
        _zone.SetFarMoveTicks(1000);   // 첫 틱(0) 뒤로는 Far 틱이 아니다
        const auto mover = AddPlayer(1, 10.0f, 10.0f);
        AddPlayer(2, 12.0f, 10.0f);    // 같은 칸 = Near
        AddPlayer(3, 60.0f, 10.0f);    // 칸 거리 2 = Far
        Tick();                        // 편입(틱 0)
        static_cast<void>(LogLine());  // 편입 틱 몫이 섞이지 않게 비운다

        mover->Get<MoveComponent>().WLock()->RequestMove(11.0f, 10.0f);
        Tick();
        const auto nearOnly = LogLine();
        EXPECT_EQ(Field(nearOnly, "MovedUnits"), "1") << nearOnly;
        EXPECT_EQ(Field(nearOnly, "MoveRecipients"), "2") << "자기 + Near 한 명, Far 는 Far 틱이 아니라 빠진다";
        EXPECT_EQ(Field(nearOnly, "MovedPlayers"), "1");
        EXPECT_EQ(Field(nearOnly, "PlayerMoveRecipients"), "2");
        EXPECT_EQ(Field(nearOnly, "RecipientsPerMove"), "2.00");

        _zone.SetFarMoveTicks(1);
        mover->Get<MoveComponent>().WLock()->RequestMove(12.0f, 11.0f);
        Tick();
        const auto withFar = LogLine();
        EXPECT_EQ(Field(withFar, "MovedUnits"), "1") << withFar;
        EXPECT_EQ(Field(withFar, "MoveRecipients"), "3") << "Far 틱에는 Far 의 사람도 받는다";
        EXPECT_EQ(Field(withFar, "RecipientsPerPlayerMove"), "3.00");

        Tick();
        const auto idle = LogLine();
        EXPECT_EQ(Field(idle, "MovedUnits"), "0") << idle;
        EXPECT_EQ(Field(idle, "RecipientsPerMove"), "0.00");
    }

    TEST_F(ZonePerfTest, DisabledZoneCountsNoMoves)
    {
        _zone.Perf().SetEnabled(false);
        const auto mover = AddPlayer(1, 10.0f, 10.0f);
        AddPlayer(2, 12.0f, 10.0f);
        Tick();
        mover->Get<MoveComponent>().WLock()->RequestMove(11.0f, 10.0f);
        Tick();
        EXPECT_EQ(Field(LogLine(), "MovedUnits"), "0");
    }

    // 분모가 정해진 주기가 아니라 넘겨준 실제 경과 시간인지 본다: 같은 250ms 가 1초면 25%, 0.5초면 50%.
    TEST(ZonePerfLogTest, PhasePercentUsesTheElapsedTimeAndResets)
    {
        const InfoLogGuard info;
        ZonePerf perf;
        perf.SetEnabled(true);
        perf.AddPhase(ZonePerf::EPhase::Units, 250ms);
        perf.AddFanout(4, 100);

        testing::internal::CaptureStdout();
        perf.LogAndReset(Common::ZoneId{7}, 1s, 3);
        const auto first = testing::internal::GetCapturedStdout();
        EXPECT_EQ(Field(first, "UnitsPct"), "25.0") << first;
        EXPECT_EQ(Field(first, "TickBypass"), "3");
        EXPECT_EQ(Field(first, "Fanouts"), "1");
        EXPECT_EQ(Field(first, "FanoutFrames"), "4");

        perf.AddPhase(ZonePerf::EPhase::Units, 250ms);
        testing::internal::CaptureStdout();
        perf.LogAndReset(Common::ZoneId{7}, 500ms, 0);
        const auto second = testing::internal::GetCapturedStdout();
        EXPECT_EQ(Field(second, "UnitsPct"), "50.0") << second;
        EXPECT_EQ(Field(second, "Fanouts"), "0") << "앞 줄이 비웠다";
    }
}

namespace
{
    using namespace std::chrono_literals;

    // 할당 계수기는 프로세스 전역이다. 테스트 동안만 켜고 앞뒤로 비운다.
    struct AllocCountGuard
    {
        AllocCountGuard()
        {
            Core::AllocCounters::Instance().SetEnabled(true);
            static_cast<void>(Core::AllocCounters::Instance().Take());
        }
        ~AllocCountGuard()
        {
            Core::AllocCounters::Instance().SetEnabled(false);
            static_cast<void>(Core::AllocCounters::Instance().Take());
        }

        AllocCountGuard(const AllocCountGuard&) = delete;
        AllocCountGuard& operator=(const AllocCountGuard&) = delete;
        AllocCountGuard(AllocCountGuard&&) = delete;
        AllocCountGuard& operator=(AllocCountGuard&&) = delete;
    };

    // 막는 버그: ReceiversOf 가 만들어 FanoutTo 로 move 만 하는 받는 사람 목록을 두 번 셌다(3 이 아니라 4).
    TEST_F(ZonePerfTest, AttackNotifyCountsEachFanoutAllocationOnce)
    {
        const auto attacker = AddPlayer(1, 10.0f, 10.0f);
        const auto target = AddPlayer(2, 12.0f, 10.0f);
        Tick();   // 편입(격자에 들어간다)

        const AllocCountGuard counting;
        _zone.NotifyAttack(Common::Z2CAttackNotify{.attacker = attacker->GetUnitId(), .target = target->GetUnitId()}, false);
        const auto values = Core::AllocCounters::Instance().Take();
        EXPECT_EQ(values[static_cast<size_t>(Core::EAllocSite::Fanout)], 3u) << "주변 목록 1 + 받는 사람 목록 1 + 본문 1";

        // 전체 팬아웃: 대상 목록 + 본문.
        _zone.Fanout(Common::Z2CAttackNotify::kPacketId, std::vector<byte>(4), Core::SessionId{});
        EXPECT_EQ(Core::AllocCounters::Instance().Take()[static_cast<size_t>(Core::EAllocSite::Fanout)], 2u);
    }

    // 막는 버그: 빈 vector(용량 0)는 할당이 아닌데 할당으로 셌다(본문 하나뿐인데 3).
    TEST_F(ZonePerfTest, NotifyWithNoReceiversCountsOnlyThePayload)
    {
        const AllocCountGuard counting;
        _zone.NotifyAttack(Common::Z2CAttackNotify{.attacker = Common::UnitId{900}, .target = Common::UnitId{901}}, false);
        EXPECT_EQ(Core::AllocCounters::Instance().Take()[static_cast<size_t>(Core::EAllocSite::Fanout)], 1u) << "본문 1만";

        _zone.Fanout(Common::Z2CAttackNotify::kPacketId, std::vector<byte>(4), Core::SessionId{});
        EXPECT_EQ(Core::AllocCounters::Instance().Take()[static_cast<size_t>(Core::EAllocSite::Fanout)], 1u);
    }

    // 유닛 수는 편입·파괴 때 고친다: 20틱마다 전 유닛을 훑으면 그 틱만 길어져 계측이 TickP99·Max 를 올린다.
    TEST_F(ZonePerfTest, UnitCountsFollowEnterAndRemoveEveryTick)
    {
        AddPlayer(1, 10.0f, 10.0f);
        AddPlayer(2, 12.0f, 10.0f);
        Tick();
        EXPECT_EQ(Field(LogLine(), "Players"), "2");

        AddPlayer(3, 14.0f, 10.0f);
        Tick();
        EXPECT_EQ(Field(LogLine(), "Players"), "3") << "들어온 다음 틱에 바로 센다";

        ASSERT_TRUE(_zone.Units().RemoveUnit(Common::UnitId{1}));
        AddPlayer(4, 16.0f, 10.0f);
        ASSERT_TRUE(_zone.Units().RemoveUnit(Common::UnitId{4}));   // 같은 틱에 들어왔다 나감
        Tick();
        const auto line = LogLine();
        EXPECT_EQ(Field(line, "Players"), "2") << line;
        EXPECT_EQ(Field(line, "Monsters"), "0");
        EXPECT_EQ(Field(line, "Loots"), "0");
    }

    // DISABLED_: 측정이라 직접 돌릴 때만. 20틱마다 오는 틱(전 유닛을 훑던 틱)과 나머지 틱의 평균이 같아야 한다.
    TEST(ZonePerfCountBench, DISABLED_CountTickVersusOtherTicks)
    {
        constexpr int32_t kUnits = 50'000;
        constexpr int32_t kTicks = 400;
        Core::SessionHolder worldLink;
        Zone zone{ZoneDef{Common::ZoneId{1}, 0.0f, 10'000.0f, 0.0f, 10'000.0f}, worldLink};
        zone.Perf().SetEnabled(true);
        zone.SetFarMoveTicks(1);   // 틱마다 Far 틱 -- 20틱마다 오는 틱이 Far 틱과 겹쳐 비교가 흐려지지 않게
        for (int32_t index = 0; index < kUnits; ++index)
        {
            zone.Units().AddUnit(TestSupport::MakePlayer(worldLink, Core::SessionId{static_cast<uint64_t>(index + 1)},
                                                         Common::PlayerId{index + 1}, Common::ZoneId{1},
                                                         static_cast<float>(index % 1000) * 10.0f, static_cast<float>(index / 1000) * 10.0f,
                                                         TestSupport::kTestClassSpec));
        }
        auto now = CombatComponent::Clock::now();
        zone.Tick(UnitTickContext{0, 0.05f, now, &zone});   // 편입
        std::vector<int64_t> countTicks;
        std::vector<int64_t> otherTicks;
        for (int32_t tick = 1; tick <= kTicks; ++tick)
        {
            now += 50ms;
            const auto started = std::chrono::steady_clock::now();
            zone.Tick(UnitTickContext{0, 0.05f, now, &zone});
            const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - started).count();
            (tick % 20 == 0 ? countTicks : otherTicks).push_back(ns);
        }
        const auto average = [](const std::vector<int64_t>& values)
        {
            return static_cast<double>(std::ranges::fold_left(values, int64_t{0}, std::plus{})) / static_cast<double>(values.size()) / 1000.0;
        };
        std::cout << std::format("[ZoneCountBench] units={} countTickAvgUs={:.1f} otherTickAvgUs={:.1f}\n", kUnits, average(countTicks),
                                 average(otherTicks));
    }
}
