#include <gtest/gtest.h>

#include "App/ZoneDef.h"
#include "Unit/MoveComponent.h"
#include "Unit/MoveValidator.h"

// 이동 검증(MoveValidator)·이동 예산(MoveBudget)·MoveComponent 의 기록과 거절 집계. 시각은 테스트가 정한다(서버가 받은 시각 흉내).
// 처리기(보정 패킷이 그 사람에게만 가는가)·존 이동에 실린 누적은 ZoneFlowTest 가 본다.
namespace
{
    using namespace std::chrono_literals;
    using Common::EMoveReject;
    using Common::Position;
    using Clock = MoveComponent::Clock;

    constexpr float kSpeed = 30.0f;   // 기사(classes.csv)
    const ZoneLimits kLimits{};       // 기본값(zone.cfg 와 같아야 한다 -- ZoneConfigTest)

    [[nodiscard]] float Cap(const ZoneLimits& limits = kLimits) { return kSpeed * limits.moveSpeedTolerance * limits.moveBudgetMaxSec; }

    constexpr WorldBounds kWorld{0.0f, 400.0f, 0.0f, 200.0f};

    [[nodiscard]] std::expected<float, EMoveReject> Check(const Position from, const Position to, const float budget,
                                                          const bool dead = false, const WorldBounds world = {})
    {
        auto limits = kLimits;
        limits.world = world;
        return MoveValidator::Validate(MoveValidator::Input{.dead = dead, .from = from, .to = to, .budget = budget}, limits);
    }

    // ── 이유별 거절 ───────────────────────────────────────────────────────────

    TEST(MoveValidatorTest, EachCheckRejectsWithItsOwnReason)
    {
        constexpr Position from{10.0f, 10.0f};
        constexpr float nan = std::numeric_limits<float>::quiet_NaN();
        constexpr float inf = std::numeric_limits<float>::infinity();

        EXPECT_EQ(Check(from, {11.0f, 10.0f}, 100.0f, true).error(), EMoveReject::Dead);
        EXPECT_EQ(Check(from, {nan, 10.0f}, 100.0f).error(), EMoveReject::NotFinite);
        EXPECT_EQ(Check(from, {10.0f, inf}, 100.0f).error(), EMoveReject::NotFinite);
        EXPECT_EQ(Check(from, {10.0f + kLimits.maxMoveStep + 1.0f, 10.0f}, 1'000.0f).error(), EMoveReject::TooFar)
            << "예산이 넉넉해도 한 번에 max_step 을 넘을 수 없다";
        EXPECT_EQ(Check(from, {15.0f, 10.0f}, 4.9f).error(), EMoveReject::TooFast);
        EXPECT_EQ(Check(from, {-0.5f, 10.0f}, 100.0f, false, kWorld).error(), EMoveReject::OutOfWorld);
        EXPECT_EQ(Check(from, {10.0f, 200.0f}, 100.0f, false, kWorld).error(), EMoveReject::OutOfWorld) << "끝은 반열린 구간";
        EXPECT_TRUE(Check(from, {0.0f, 10.0f}, 1'000.0f, false, kWorld)) << "왼쪽 끝은 안";

        const auto ok = Check(from, {13.0f, 14.0f}, 5.0f);
        ASSERT_TRUE(ok);
        EXPECT_FLOAT_EQ(*ok, 5.0f) << "통과하면 깎을 거리(3-4-5)를 돌려준다";
    }

    // 앞 단락이 먼저다: 쓰러진 사람의 NaN 은 Dead(세지 않는 이유)다.
    TEST(MoveValidatorTest, ChecksRunInOrder)
    {
        constexpr float nan = std::numeric_limits<float>::quiet_NaN();
        EXPECT_EQ(Check({0, 0}, {nan, nan}, 0.0f, true).error(), EMoveReject::Dead);
        EXPECT_EQ(Check({0, 0}, {500.0f, 0}, 0.0f).error(), EMoveReject::TooFar) << "멀고 빠르면 TooFar";
        EXPECT_EQ(Check({0, 0}, {500.0f, 0}, 0.0f, false, kWorld).error(), EMoveReject::OutOfWorld) << "월드 밖이 거리보다 먼저";
    }

    // ── 이동 예산 ─────────────────────────────────────────────────────────────

    TEST(MoveBudgetTest, StartsFullThenRefillsAtSpeedTimesToleranceUpToTheCap)
    {
        const auto t0 = Clock::now();
        MoveBudget budget;
        budget.Refill(t0, kSpeed, kLimits);
        EXPECT_FLOAT_EQ(budget.Available(), Cap()) << "처음은 가득(입장 직후 몰려 온 이동)";

        budget.Spend(Cap());
        EXPECT_FLOAT_EQ(budget.Available(), 0.0f);

        budget.Refill(t0 + 100ms, kSpeed, kLimits);
        EXPECT_NEAR(budget.Available(), kSpeed * kLimits.moveSpeedTolerance * 0.1f, 1e-3f) << "0.1초치";

        budget.Refill(t0 + 100ms, kSpeed, kLimits);
        EXPECT_NEAR(budget.Available(), kSpeed * kLimits.moveSpeedTolerance * 0.1f, 1e-3f) << "같은 시각은 더하지 않는다";

        budget.Refill(t0 + 1h, kSpeed, kLimits);
        EXPECT_FLOAT_EQ(budget.Available(), Cap()) << "오래 서 있어도 상한까지";

        budget.Spend(Cap() * 2);
        EXPECT_FLOAT_EQ(budget.Available(), 0.0f) << "음수가 되지 않는다";
    }

    // ── MoveComponent: 기록과 예산 ─────────────────────────────────────────────

    class MoveRequestTest : public ::testing::Test
    {
    protected:
        [[nodiscard]] std::expected<void, MoveComponent::MoveRejection> Send(const float x, const float y, const Clock::time_point at,
                                                                             const bool dead = false)
        {
            return _move.TryRequestMove(MoveComponent::MoveRequest{.to = {x, y}, .dead = dead, .moveSpeed = kSpeed, .now = at},
                                        _limits);
        }

        // 클라이언트처럼 일정한 속도로 걷는다: 0.05초마다 speed x 0.05. 받은 시각은 at(i) 가 정한다. 보낸 보정 수를 돌려준다.
        template <typename TArrival>
        int32_t Walk(const int32_t steps, const float speed, TArrival&& at)
        {
            int32_t corrections = 0;
            for (int32_t i = 1; i <= steps; ++i)
            {
                _x += speed * 0.05f;
                if (const auto result = Send(_x, 0.0f, at(i)); !result && !result.error().silent)
                {
                    ++corrections;
                    _x = result.error().correctTo.x;   // 보정이 곧바로 닿은 클라이언트(RTT 는 CorrectionArrivingAnRttLaterIsCountedOnce)
                }
                (void)_move.ApplyRequestWithin(nullptr);
            }
            return corrections;
        }

        ZoneLimits _limits{};
        MoveComponent _move{0.0f, 0.0f};
        float _x{};
        Clock::time_point _t0 = Clock::now();
    };

    TEST_F(MoveRequestTest, SteadyWalkAtClassSpeedIsNeverRejected)
    {
        EXPECT_EQ(Walk(600, kSpeed, [this](const int32_t i) { return _t0 + i * 50ms; }), 0) << "30초";
    }

    // 네트워크가 멈췄다가 한꺼번에 온 정상 이동: 상한(1.2 x 1초 = 1.2초치)까지는 받아 준다.
    TEST_F(MoveRequestTest, BunchedNormalMovesAfterAStallPass)
    {
        ASSERT_EQ(Walk(40, kSpeed, [this](const int32_t i) { return _t0 + i * 50ms; }), 0);

        // 다음 1초(20번) 분량이 1초 늦게 몰려 온다.
        const auto stallEnd = _t0 + 3s;
        EXPECT_EQ(Walk(20, kSpeed, [stallEnd](const int32_t) { return stallEnd; }), 0);
        EXPECT_EQ(Walk(200, kSpeed, [stallEnd](const int32_t i) { return stallEnd + i * 50ms; }), 0) << "그 뒤 평소대로";
    }

    TEST_F(MoveRequestTest, BunchLongerThanTheCapIsRejected)
    {
        // 2초치(60)를 한 시각에: 상한 36 을 넘는 만큼 거절된다(제자리 보정 뒤에도 같은 시각이면 예산이 없다).
        EXPECT_GT(Walk(40, kSpeed, [this](const int32_t) { return _t0 + 1ms; }), 0);
    }

    // 여유(1.2) 안의 빠르기는 통과하고, 넘으면 예산이 바닥난 뒤부터 거절된다.
    TEST_F(MoveRequestTest, SustainedSpeedOverTheToleranceIsRejected)
    {
        EXPECT_EQ(Walk(600, kSpeed * 1.15f, [this](const int32_t i) { return _t0 + i * 50ms; }), 0) << "여유 안";

        const auto later = _t0 + 1min;
        const auto rejected = Walk(600, kSpeed * 1.5f, [later](const int32_t i) { return later + i * 50ms; });
        EXPECT_GT(rejected, 0) << "1.5배";
        EXPECT_EQ(_move.GetRejects(), static_cast<uint32_t>(rejected));
    }

    // 경계 밖 요청은 틱이 지워 확정 좌표로 되돌리지만(존 이동 대기), 클라이언트는 계속 앞으로 보낸다. 확정 좌표에서 재면
    // 같은 길을 틱마다 다시 깎아 정상 이동이 TooFast 가 된다.
    TEST_F(MoveRequestTest, MovesWhileCrossingAreMeasuredFromTheLastAcceptedRequest)
    {
        const ZoneDef zone{Common::ZoneId{1}, -100.0f, 10.0f, -100.0f, 100.0f};
        int32_t rejected = 0;
        for (int32_t i = 1; i <= 40; ++i)   // 2초 동안 경계(10)를 넘어 30 만큼
        {
            _x += 1.5f;
            if (!Send(_x, 0.0f, _t0 + i * 50ms))
            {
                ++rejected;
            }
            (void)_move.ApplyRequestWithin(&zone);
        }
        EXPECT_EQ(rejected, 0);
        EXPECT_LT(_move.GetPosition().x, 10.0f) << "확정은 존 안에서 멈췄다(전제)";
    }

    // 보정은 RTT 뒤에 닿는다. 그 사이 클라이언트가 예측 위치에서 보낸 이동(RTT/0.05초 개)은 같은 사건이다.
    TEST_F(MoveRequestTest, CorrectionArrivingAnRttLaterIsCountedOnce)
    {
        constexpr int32_t kRttSteps = 4;   // RTT 200ms
        const auto at = [this](const int32_t i) { return _t0 + i * 50ms; };
        int32_t i = 1;
        for (; i <= 20; ++i)
        {
            _x += 1.5f;
            ASSERT_TRUE(Send(_x, 0.0f, at(i)));
            (void)_move.ApplyRequestWithin(nullptr);
        }

        _x += 60.0f;   // 프레임이 2초 멈춘 클라이언트가 한 번에 보냈다(상한 36 밖)
        const auto first = Send(_x, 0.0f, at(i++));
        ASSERT_FALSE(first);
        const float correctTo = first.error().correctTo.x;

        int32_t corrections = 1;
        for (int32_t k = 0; k < kRttSteps; ++k, ++i)
        {
            _x += 1.5f;
            const auto late = Send(_x, 0.0f, at(i));
            ASSERT_FALSE(late) << "예측 위치에서 온 이동은 받지 않는다";
            corrections += late.error().silent ? 0 : 1;
        }
        EXPECT_EQ(corrections, 1) << "보정은 한 번만: 늦게 닿는 보정이 클라이언트를 여러 번 되돌리지 않는다";

        _x = correctTo;   // 보정이 닿았다
        for (int32_t k = 0; k < 100; ++k, ++i)
        {
            _x += 1.5f;
            ASSERT_TRUE(Send(_x, 0.0f, at(i))) << k;
            (void)_move.ApplyRequestWithin(nullptr);
        }
        EXPECT_EQ(_move.GetRejects(), 1u);
    }

    TEST_F(MoveRequestTest, RejectedMoveKeepsThePositionAndCorrectsToTheLastAccepted)
    {
        ASSERT_TRUE(Send(3.0f, 0.0f, _t0));
        const auto rejected = Send(3.0f + _limits.maxMoveStep + 1.0f, 0.0f, _t0 + 50ms);
        ASSERT_FALSE(rejected);
        EXPECT_EQ(rejected.error().reason, EMoveReject::TooFar);
        EXPECT_FLOAT_EQ(rejected.error().correctTo.x, 3.0f) << "받아들인 마지막 요청(아직 틱이 확정하기 전이어도)";

        (void)_move.ApplyRequestWithin(nullptr);
        EXPECT_FLOAT_EQ(_move.GetPosition().x, 3.0f) << "거절된 좌표로는 가지 않는다";

        EXPECT_TRUE(Send(4.0f, 0.0f, _t0 + 100ms)) << "보정 좌표에서 다시 걸으면 바로 받는다(연속 거절 없음)";
    }

    TEST_F(MoveRequestTest, RejectedMoveDoesNotSpendTheBudget)
    {
        ASSERT_TRUE(Send(0.0f, 0.0f, _t0));
        const float before = _move.GetBudgetForTest();
        ASSERT_FALSE(Send(Cap() + 1.0f, 0.0f, _t0));
        EXPECT_FLOAT_EQ(_move.GetBudgetForTest(), before);
        EXPECT_TRUE(Send(Cap() - 1.0f, 0.0f, _t0)) << "남은 예산 그대로 쓴다";
    }

    // ── 거절 집계·로그 줄이기 ──────────────────────────────────────────────────

    // 거절마다 보정 좌표에서 다시 걸어(통과) 기다림이 끝난 클라이언트다: 사건마다 세고 로그는 초당 한 줄.
    TEST_F(MoveRequestTest, RejectsAreCountedAndLoggedAtMostOncePerSecond)
    {
        constexpr float nan = std::numeric_limits<float>::quiet_NaN();
        const auto reject = [this, nan](const Clock::time_point at)
        {
            const auto result = Send(nan, 0.0f, at);
            EXPECT_FALSE(result);
            EXPECT_FALSE(result.error().silent);
            EXPECT_TRUE(Send(0.0f, 0.0f, at)) << "보정 좌표에서 다시";
            return result.error();
        };

        const auto first = reject(_t0);
        EXPECT_EQ(first.rejects, 1u);
        EXPECT_TRUE(first.log) << "처음은 남긴다";
        EXPECT_EQ(first.suppressed, 0u);

        EXPECT_FALSE(reject(_t0 + 300ms).log);
        EXPECT_FALSE(reject(_t0 + 999ms).log);
        EXPECT_EQ(_move.GetRejectStats().suppressed, 2u) << "퇴장 로그가 남길 수";

        const auto second = reject(_t0 + 1s);
        EXPECT_TRUE(second.log) << "1초 뒤";
        EXPECT_EQ(second.rejects, 4u) << "접속 후 누적";
        EXPECT_EQ(second.suppressed, 2u) << "그 사이 남기지 않은 수";

        const auto third = reject(_t0 + 5s);
        EXPECT_TRUE(third.log);
        EXPECT_EQ(third.suppressed, 0u);
        EXPECT_EQ(_move.GetRejects(), 5u);
    }

    // 보정이 닿기 전 날아오던 이동은 기다리는 동안 조용히 버리고, 기다림이 지나도 다시 걷지 않으면 보정을 한 번 더 보낸다.
    TEST_F(MoveRequestTest, RejectsWhileWaitingForTheCorrectionAreSilentUntilTheWaitEnds)
    {
        constexpr float nan = std::numeric_limits<float>::quiet_NaN();
        ASSERT_FALSE(Send(nan, 0.0f, _t0));
        for (const auto at : {_t0 + 10ms, _t0 + 500ms, _t0 + MoveComponent::kCorrectionWait - 1ms})
        {
            const auto result = Send(nan, 0.0f, at);
            ASSERT_FALSE(result);
            EXPECT_TRUE(result.error().silent);
        }
        EXPECT_EQ(_move.GetRejects(), 1u);

        const auto again = Send(nan, 0.0f, _t0 + MoveComponent::kCorrectionWait);
        ASSERT_FALSE(again);
        EXPECT_FALSE(again.error().silent) << "보정이 닿지 않았을 수 있어 다시 보낸다";
        EXPECT_EQ(_move.GetRejects(), 2u);
    }

    // 되돌림(같은 존 W2ZEnterZone -> Teleport): 기준 좌표는 묶인 좌표가 되고 예산은 존 이동 대기 중 쓴 만큼 줄어든 채 이어진다
    // (새 존 입장은 새 MoveComponent 라 가득 -- ZoneFlowTest.FirstMoveAfterAHandoffIsMeasuredFromTheHead).
    TEST_F(MoveRequestTest, TeleportResetsTheReferencePointButKeepsTheBudget)
    {
        const ZoneDef zone{Common::ZoneId{1}, -100.0f, 10.0f, -100.0f, 100.0f};
        for (int32_t i = 1; i <= 40; ++i)   // 존 이동을 2초 기다리는 동안 경계(10)를 넘어 60 까지
        {
            _x += 1.5f;
            ASSERT_TRUE(Send(_x, 0.0f, _t0 + i * 50ms));
            (void)_move.ApplyRequestWithin(&zone);
        }
        const float budgetBefore = _move.GetBudgetForTest();

        _move.Teleport(9.99f, 0.0f);   // World 가 대상 존을 못 찾아 경계 안으로 묶어 되돌렸다
        EXPECT_FLOAT_EQ(_move.GetBudgetForTest(), budgetBefore) << "예산은 그대로";

        const auto stale = Send(_x + 1.5f, 0.0f, _t0 + 2050ms);   // 넘었던 좌표에서 이어 간 이동(61.5: 묶인 좌표에서 51.5)
        ASSERT_FALSE(stale);
        EXPECT_EQ(stale.error().reason, EMoveReject::TooFast);
        EXPECT_FLOAT_EQ(stale.error().correctTo.x, 9.99f) << "묶인 좌표로 보정";
        EXPECT_FALSE(stale.error().silent);

        EXPECT_TRUE(Send(9.99f - 1.5f, 0.0f, _t0 + 2100ms)) << "묶인 좌표에서 1.5";
    }

    TEST_F(MoveRequestTest, DeadIsNeitherCountedNorLogged)
    {
        const auto result = Send(1.0f, 0.0f, _t0, true);
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error().reason, EMoveReject::Dead);
        EXPECT_FALSE(result.error().log);
        EXPECT_EQ(_move.GetRejects(), 0u);
    }

    TEST_F(MoveRequestTest, RestoredRejectsKeepCountingAcrossZones)
    {
        _move.RestoreRejects(9);
        const auto result = Send(_limits.maxMoveStep * 2, 0.0f, _t0);
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error().rejects, 10u);
    }
}
