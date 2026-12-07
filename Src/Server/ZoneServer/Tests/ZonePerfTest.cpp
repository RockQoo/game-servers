#include <gtest/gtest.h>

#include "TestClasses.h"
#include "TestPlayer.h"
#include "Player/Player.h"
#include "Unit/MoveComponent.h"
#include "Zone/Zone.h"
#include "Zone/ZonePerf.h"

#include "Server/Core/Src/Network/SessionHolder.h"

// 존 부하 지표(ZonePerf, 12-07 리뷰 C1-13): 이동 1건당 받은 사람 수(Zone::UpdateAoi 가 센다)와 [Perf] 존 줄의 비율·초기화.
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

    // "Key : 값" 에서 값(숫자 문자열). 없으면 빈 문자열.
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

        // [Perf] 존 줄 하나를 남기고 그 줄을 돌려준다.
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

    // 한 사람이 움직이면 Near 의 사람(자기 포함)이 받는다. Far 의 사람은 Far 틱에만 받는다.
    TEST_F(ZonePerfTest, MoveCountsNearRecipientsAndFarOnlyOnFarTicks)
    {
        _zone.SetFarMoveTicks(1000);   // 첫 틱(0) 뒤로는 Far 틱이 아니다
        const auto mover = AddPlayer(1, 10.0f, 10.0f);
        AddPlayer(2, 12.0f, 10.0f);    // 같은 칸 = Near
        AddPlayer(3, 60.0f, 10.0f);    // 칸 거리 2 = Far
        Tick();                        // 편입(틱 0)
        static_cast<void>(LogLine());  // 편입 틱 몫을 비운다

        mover->Get<MoveComponent>().WLock()->RequestMove(11.0f, 10.0f);
        Tick();
        const auto nearOnly = LogLine();
        EXPECT_EQ(Field(nearOnly, "MovedUnits"), "1") << nearOnly;
        EXPECT_EQ(Field(nearOnly, "MoveRecipients"), "2") << "자기 + Near 한 명, Far 는 Far 틱이 아니라 빠진다";
        EXPECT_EQ(Field(nearOnly, "MovedPlayers"), "1");
        EXPECT_EQ(Field(nearOnly, "PlayerMoveRecipients"), "2");
        EXPECT_EQ(Field(nearOnly, "RecipientsPerMove"), "2.00");

        _zone.SetFarMoveTicks(1);      // 이제 틱마다 Far 틱
        mover->Get<MoveComponent>().WLock()->RequestMove(12.0f, 11.0f);
        Tick();
        const auto withFar = LogLine();
        EXPECT_EQ(Field(withFar, "MovedUnits"), "1") << withFar;
        EXPECT_EQ(Field(withFar, "MoveRecipients"), "3") << "Far 틱에는 Far 의 사람도 받는다";
        EXPECT_EQ(Field(withFar, "RecipientsPerPlayerMove"), "3.00");

        // 아무도 안 움직이면 0 이고(앞 줄이 비웠다) 비율은 0.00.
        Tick();
        const auto idle = LogLine();
        EXPECT_EQ(Field(idle, "MovedUnits"), "0") << idle;
        EXPECT_EQ(Field(idle, "RecipientsPerMove"), "0.00");
    }

    // 꺼져 있으면 틱이 이동 수를 넘기지 않는다.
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

    // 단계 비율의 분모는 넘겨준 실제 경과 시간이다(12-07 리뷰 C1-06): 같은 250ms 가 1초 구간이면 25%, 0.5초 구간이면 50%.
    // 건너뛴 박자 수는 그대로 찍고, 읽은 값은 비운다.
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
