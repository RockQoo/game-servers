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

        // 1초 걸은 뒤 상한(36)을 한 걸음 넘는 몰림으로 보정 하나를 만든다. 몰림 시각에 예산은 바닥이다.
        struct Correction
        {
            float to{};
            Clock::time_point at;
        };
        [[nodiscard]] Correction CorrectOnce()
        {
            for (int32_t i = 1; i <= 20; ++i)
            {
                _x += 1.5f;
                EXPECT_TRUE(Send(_x, 0.0f, _t0 + i * 50ms));
                (void)_move.ApplyRequestWithin(nullptr);
            }
            const auto bunchAt = _t0 + 21 * 50ms;
            for (int32_t k = 1; k <= 24; ++k)
            {
                _x += 1.5f;
                EXPECT_TRUE(Send(_x, 0.0f, bunchAt));
            }
            _x += 1.5f;
            const auto first = Send(_x, 0.0f, bunchAt);
            EXPECT_FALSE(first);
            return Correction{.to = first ? _x : first.error().correctTo.x, .at = bunchAt};
        }

        // 보정이 닿기 전 예측 위치에서 날아온 이동. 모두 조용히 버려져야 한다.
        void SendPredicted(const int32_t steps, const Clock::time_point from)
        {
            for (int32_t k = 1; k <= steps; ++k)
            {
                _x += 1.5f;
                const auto late = Send(_x, 0.0f, from + k * 50ms);
                EXPECT_TRUE(!late && late.error().silent) << k;
            }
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
        ASSERT_TRUE(Send(_x, 0.0f, at(i))) << "보정 좌표를 되보낸다";
        for (int32_t k = 0; k < 100; ++k, ++i)
        {
            _x += 1.5f;
            ASSERT_TRUE(Send(_x, 0.0f, at(i))) << k;
            (void)_move.ApplyRequestWithin(nullptr);
        }
        EXPECT_EQ(_move.GetRejects(), 1u);
    }

    // 몰림이 상한을 한 걸음만 넘으면 보정이 닿기 전 예측 이동이 예산을 따라잡는다(예산은 초당 1.2배로 차고 거리는 1배로 는다).
    // 그 이동으로 기다림이 끝나면 늦게 닿은 보정이 클라이언트를 뒤로 되돌리고 다음 이동이 새 사건으로 다시 보정된다.
    TEST_F(MoveRequestTest, PredictedMovesCatchingUpWithTheBudgetDoNotEndTheWait)
    {
        constexpr int32_t kRttSteps = 6;   // RTT 300ms
        const auto at = [this](const int32_t i) { return _t0 + i * 50ms; };
        int32_t i = 1;
        for (; i <= 20; ++i)
        {
            _x += 1.5f;
            ASSERT_TRUE(Send(_x, 0.0f, at(i)));
            (void)_move.ApplyRequestWithin(nullptr);
        }

        const auto bunchAt = at(i++);   // 한 틱 쉬어 예산이 상한까지 찼다
        for (int32_t k = 1; k <= 24; ++k)   // 상한 36 까지 한 시각에
        {
            _x += 1.5f;
            ASSERT_TRUE(Send(_x, 0.0f, bunchAt)) << k;
        }
        _x += 1.5f;
        const auto first = Send(_x, 0.0f, bunchAt);
        ASSERT_FALSE(first) << "한 걸음 넘음";
        ASSERT_EQ(first.error().reason, EMoveReject::TooFast);
        const float correctTo = first.error().correctTo.x;

        int32_t corrections = 1;
        for (int32_t k = 0; k < kRttSteps; ++k, ++i)
        {
            _x += 1.5f;
            const auto late = Send(_x, 0.0f, at(i));
            EXPECT_FALSE(late) << "보정이 닿기 전 예측 위치에서 온 이동: " << k;
            corrections += (!late && !late.error().silent) ? 1 : 0;
        }

        _x = correctTo;   // 보정이 닿았다
        ASSERT_TRUE(Send(_x, 0.0f, at(i))) << "보정 좌표를 되보낸다";
        for (int32_t k = 0; k < 100; ++k, ++i)
        {
            _x += 1.5f;
            const auto result = Send(_x, 0.0f, at(i));
            if (!result && !result.error().silent)
            {
                ++corrections;
                _x = result.error().correctTo.x;
            }
            (void)_move.ApplyRequestWithin(nullptr);
        }
        EXPECT_EQ(corrections, 1) << "앞뒤로 튀지 않는다";
        EXPECT_EQ(_move.GetRejects(), 1u);
        EXPECT_FLOAT_EQ(_move.GetPosition().x, correctTo + 150.0f) << "보정 좌표에서 이어 걸었다";
        EXPECT_EQ(_move.GetRejectStats().dropped, static_cast<uint32_t>(kRttSteps)) << "기다림 중 버린 이동은 따로 센다";
    }

    // 몰림 끝에 남은 예산이 한 걸음에 조금 모자라 보정되면, 보정이 닿기 전 예측 이동이 보정 좌표 바로 옆(3.0)에서 예산 안으로 온다.
    // 그 이동으로 기다림이 끝나면 늦게 닿은 보정의 되보내기가 뒤로 가는 이동(TooFast)이 되어 두 번째 보정이 나가고 앞뒤로 튄다.
    TEST_F(MoveRequestTest, PredictedMoveRightNextToTheCorrectionDoesNotEndTheWait)
    {
        constexpr int32_t kRttSteps = 8;   // RTT 400ms
        const auto at = [this](const int32_t i) { return _t0 + i * 50ms; };
        for (int32_t i = 1; i <= 20; ++i)
        {
            _x += 1.5f;
            ASSERT_TRUE(Send(_x, 0.0f, at(i)));
            (void)_move.ApplyRequestWithin(nullptr);
        }

        const auto bunchAt = at(21);
        for (int32_t k = 1; k <= 23; ++k)   // 남은 예산 1.5
        {
            _x += 1.5f;
            ASSERT_TRUE(Send(_x, 0.0f, bunchAt)) << k;
        }
        _x += 0.2f;   // 남은 예산 1.3
        ASSERT_TRUE(Send(_x, 0.0f, bunchAt));
        _x += 1.5f;
        const auto first = Send(_x, 0.0f, bunchAt);
        ASSERT_FALSE(first) << "예산 1.3 에 1.5 걸음";
        ASSERT_FALSE(first.error().silent);
        const float correctTo = first.error().correctTo.x;

        // 몰림이 끝나 50ms 뒤 예측 이동이 보정 좌표 +3.0 으로 온다(예산 3.1). 그 뒤로도 예측 위치에서 걷는다.
        int32_t corrections = 1;
        _x = correctTo;
        for (int32_t k = 1; k < kRttSteps; ++k)
        {
            _x += (k == 1) ? 3.0f : 1.5f;
            const auto late = Send(_x, 0.0f, bunchAt + k * 50ms);
            EXPECT_FALSE(late) << "보정이 닿기 전 예측 위치에서 온 이동: " << k;
            corrections += (!late && !late.error().silent) ? 1 : 0;
        }

        // 보정이 닿아 클라이언트가 보정 좌표를 그대로 되보내고 거기서 다시 걷는다.
        _x = correctTo;
        EXPECT_TRUE(Send(_x, 0.0f, bunchAt + kRttSteps * 50ms)) << "되보내기가 기다림을 끝낸다";
        EXPECT_EQ(_move.GetRejects(), 1u) << "되보내기에 두 번째 보정이 나가지 않는다";
        (void)_move.ApplyRequestWithin(nullptr);
        for (int32_t k = 1; k <= 40; ++k)
        {
            _x += 1.5f;
            const auto result = Send(_x, 0.0f, bunchAt + (kRttSteps + k) * 50ms);
            if (!result && !result.error().silent)
            {
                ++corrections;
                _x = result.error().correctTo.x;
            }
            (void)_move.ApplyRequestWithin(nullptr);
        }
        EXPECT_EQ(corrections, 1) << "앞뒤로 튀지 않는다";
        EXPECT_EQ(_move.GetRejects(), 1u);
        EXPECT_FLOAT_EQ(_move.GetPosition().x, correctTo + 60.0f) << "보정 좌표에서 이어 걸었다";
    }

    // RTT 가 기다림(1초)보다 길어 보정 좌표로 돌아오지 않으면, 예산 안의 이동이어도 기다림이 지난 첫 이동에 보정을 다시 보낸다.
    TEST_F(MoveRequestTest, CorrectionIsResentWhenTheWaitRunsOut)
    {
        const auto at = [this](const int32_t i) { return _t0 + i * 50ms; };
        int32_t i = 1;
        for (; i <= 20; ++i)
        {
            _x += 1.5f;
            ASSERT_TRUE(Send(_x, 0.0f, at(i)));
        }
        const auto bunchAt = at(i);
        for (int32_t k = 1; k <= 24; ++k)
        {
            _x += 1.5f;
            ASSERT_TRUE(Send(_x, 0.0f, bunchAt));
        }
        _x += 1.5f;
        const auto first = Send(_x, 0.0f, bunchAt);
        ASSERT_FALSE(first);
        const float correctTo = first.error().correctTo.x;

        int32_t resent = 0;
        for (int32_t k = 1; k <= 30; ++k)   // 1.5초 동안 보정이 닿지 않은 클라이언트
        {
            _x += 1.5f;
            const auto late = Send(_x, 0.0f, bunchAt + k * 50ms);
            ASSERT_FALSE(late) << k;
            if (late.error().silent)
            {
                EXPECT_NE(k, 20) << "기다림이 지난 뒤에도 버렸다";
                continue;
            }
            ++resent;
            EXPECT_EQ(k, 20) << "기다림(1초)이 지난 첫 이동";
            EXPECT_EQ(late.error().reason, EMoveReject::TooFast) << "처음 이유 그대로";
            EXPECT_FLOAT_EQ(late.error().correctTo.x, correctTo);
            EXPECT_EQ(late.error().dropped, 19u) << "로그 줄에 실을 버린 수";
        }
        EXPECT_EQ(resent, 1);
        EXPECT_EQ(_move.GetRejects(), 2u);
        EXPECT_EQ(_move.GetRejectStats().dropped, 29u);
    }

    // 보정 좌표를 되보내지 않고 거기서 바로 걷는 클라이언트는 정상 걸음이 1초 동안 버려지고 보정이 한 번 더 나간다(재보정으로 맞춰진다).
    // 클라이언트·봇이 보정 좌표를 바로 다시 보내는(아래 TC) 이유다.
    TEST_F(MoveRequestTest, WithoutTheCorrectionEchoTheFirstStepIsDroppedForTheWholeWait)
    {
        constexpr int32_t kRttSteps = 4;
        const auto [correctTo, correctedAt] = CorrectOnce();
        SendPredicted(kRttSteps, correctedAt);

        _x = correctTo + 1.5f;   // 보정이 닿았고 첫 송신까지 0.05초를 걸었다
        int32_t step = kRttSteps + 1;
        auto result = Send(_x, 0.0f, correctedAt + step * 50ms);
        ASSERT_FALSE(result);
        EXPECT_TRUE(result.error().silent);

        int32_t dropped = 1;
        for (++step; step <= 40; ++step)
        {
            _x += 1.5f;
            result = Send(_x, 0.0f, correctedAt + step * 50ms);
            ASSERT_FALSE(result) << step;
            if (!result.error().silent)
            {
                break;
            }
            ++dropped;
        }
        EXPECT_EQ(step, 20) << "기다림(1초)이 지나서야 다시 보정한다";
        EXPECT_EQ(dropped, 20 - kRttSteps - 1) << "그동안 정상 걸음이 모두 버려졌다";
        EXPECT_EQ(_move.GetRejects(), 2u) << "한 사건에 보정 두 번";
    }

    // 클라이언트·봇은 보정을 받으면 그 좌표를 바로 한 번 보낸다(거리 0). 그 뒤 첫 걸음은 길이와 상관없이 예산으로만 잰다.
    TEST_F(MoveRequestTest, CorrectionEchoEndsTheWait)
    {
        constexpr int32_t kRttSteps = 4;
        const auto [correctTo, correctedAt] = CorrectOnce();
        SendPredicted(kRttSteps, correctedAt);

        int32_t step = kRttSteps + 1;
        _x = correctTo;
        ASSERT_TRUE(Send(_x, 0.0f, correctedAt + step * 50ms)) << "보정 좌표 그대로 = 거리 0";
        (void)_move.ApplyRequestWithin(nullptr);

        _x += 4.5f;   // 프레임 0.1초 + 송신 간격 0.05초
        ++step;
        ASSERT_TRUE(Send(_x, 0.0f, correctedAt + step * 50ms)) << "기다림이 끝나 예산으로만 잰다";
        (void)_move.ApplyRequestWithin(nullptr);

        for (int32_t k = 0; k < 40; ++k)
        {
            ++step;
            _x += 1.5f;
            ASSERT_TRUE(Send(_x, 0.0f, correctedAt + step * 50ms)) << k;
            (void)_move.ApplyRequestWithin(nullptr);
        }
        EXPECT_EQ(_move.GetRejects(), 1u);
        EXPECT_FLOAT_EQ(_move.GetPosition().x, _x);
    }

    // 기다림은 보정 좌표 그대로의 이동(부동소수 오차 kCorrectionEchoEpsilon 까지)으로만 끝난다. 예산 안의 한 걸음도 버린다.
    TEST_F(MoveRequestTest, OnlyTheCorrectedPositionEndsTheWait)
    {
        const auto [correctTo, correctedAt] = CorrectOnce();

        for (const float offset : {0.01f, -0.01f, 1.5f})
        {
            const auto step = Send(correctTo + offset, 0.0f, correctedAt + 200ms);
            ASSERT_FALSE(step) << offset;
            EXPECT_TRUE(step.error().silent) << offset << ": 예산 안이어도 보정 좌표가 아니면 버린다";
        }

        EXPECT_TRUE(Send(correctTo + MoveComponent::kCorrectionEchoEpsilon * 0.5f, 0.0f, correctedAt + 250ms)) << "부동소수 오차 안";
        EXPECT_TRUE(Send(correctTo + 8.0f, 0.0f, correctedAt + 500ms)) << "기다림이 끝났다";
        EXPECT_EQ(_move.GetRejects(), 1u);
    }

    // 봇 gather 는 1초마다 모임 원(반지름 5) 안을 최대 10 뛴다. 보정 뒤 그 점프는 보정 좌표가 아니라, 보정 좌표를 다시 보내지 않으면
    // "버림 → 기다림이 지난 다음 점프에 재보정 → 버림"이 이어진다.
    TEST_F(MoveRequestTest, GatherJumpsAfterACorrectionAreTrappedOnlyWithoutTheEcho)
    {
        for (const bool echo : {false, true})
        {
            _move = MoveComponent{0.0f, 0.0f};
            _x = 0.0f;
            const auto [correctTo, correctedAt] = CorrectOnce();
            float clientX = correctTo;   // 보정이 닿았다
            auto now = correctedAt + 200ms;
            if (echo)
            {
                ASSERT_TRUE(Send(clientX, 0.0f, now));
            }

            int32_t corrections = 0;
            for (int32_t jump = 0; jump < 10; ++jump)
            {
                now += 1s;
                clientX = correctTo + ((jump % 2 == 0) ? 8.0f : -8.0f);
                if (const auto result = Send(clientX, 0.0f, now); !result && !result.error().silent)
                {
                    ++corrections;
                    clientX = result.error().correctTo.x;
                    if (echo)
                    {
                        ASSERT_TRUE(Send(clientX, 0.0f, now));
                    }
                }
            }
            if (echo)
            {
                EXPECT_EQ(corrections, 0) << "보정 좌표를 다시 보낸 봇";
                EXPECT_EQ(_move.GetRejects(), 1u);
            }
            else
            {
                EXPECT_GE(corrections, 8) << "다시 보내지 않으면 점프마다 재보정";
            }
        }
    }

    // 존 이동 대기 중 떠나는 존(A)이 보낸 보정은 새 존(B)의 기다림으로 넘어가지 않는다(와이어에 싣지 않는다). B 에서 늦게 닿은
    // 보정 좌표를 바로 다시 보내면, B 가 받아들이거나(뒤로 점프, 양쪽 같은 좌표) B 의 보정 한 번으로 끝나고 고리에 갇히지 않는다.
    TEST_F(MoveRequestTest, CorrectionFromTheZoneBeingLeftSettlesInTheNewZoneWithAtMostOneMoreCorrection)
    {
        for (const int32_t rttSteps : {6, 20})
        {
            MoveComponent zoneA{60.0f, 0.0f};
            const auto sendTo = [this](MoveComponent& move, const float x, const Clock::time_point at) {
                return move.TryRequestMove(MoveComponent::MoveRequest{.to = {x, 0.0f}, .moveSpeed = kSpeed, .now = at}, _limits);
            };

            // A: 몰림으로 예산을 다 쓰고(60 → 96), 경계(100)를 넘어 걷다가(head 100.5) 한 프레임 길게 걸어 보정된다.
            float clientX = 60.0f;
            for (int32_t k = 1; k <= 24; ++k)
            {
                clientX += 1.5f;
                ASSERT_TRUE(sendTo(zoneA, clientX, _t0));
            }
            for (int32_t k = 1; k <= 6; ++k)
            {
                clientX += 1.5f;
                ASSERT_TRUE(sendTo(zoneA, clientX, _t0 + k * 50ms)) << k;
            }
            constexpr float head = 100.5f;
            clientX += 4.0f;
            const auto fromA = sendTo(zoneA, clientX, _t0 + 7 * 50ms);
            ASSERT_FALSE(fromA);
            ASSERT_FALSE(fromA.error().silent);
            ASSERT_FLOAT_EQ(fromA.error().correctTo.x, 105.0f);

            // B: 입장 기준 좌표는 head, 누적은 이어 센다. 보정이 클라이언트에 닿는 것은 A 가 보낸 뒤 RTT.
            MoveComponent zoneB{head, 0.0f};
            zoneB.RestoreRejects(zoneA.GetRejects());
            struct Inbound
            {
                int32_t step;
                float to;
            };
            std::vector<Inbound> inbox{{7 + rttSteps, fromA.error().correctTo.x}};
            int32_t correctionsFromB = 0;
            for (int32_t step = 8; step <= 8 + rttSteps * 3 + 40; ++step)
            {
                const auto at = _t0 + step * 50ms;
                std::vector<Inbound> sent;
                for (auto it = inbox.begin(); it != inbox.end();)
                {
                    if (it->step > step)
                    {
                        ++it;
                        continue;
                    }
                    clientX = it->to;
                    it = inbox.erase(it);
                    if (const auto echo = sendTo(zoneB, clientX, at); !echo && !echo.error().silent)
                    {
                        ++correctionsFromB;
                        sent.push_back(Inbound{step + rttSteps, echo.error().correctTo.x});
                    }
                }
                inbox.insert(inbox.end(), sent.begin(), sent.end());
                clientX += 1.5f;
                if (const auto result = sendTo(zoneB, clientX, at); !result && !result.error().silent)
                {
                    ++correctionsFromB;
                    inbox.push_back(Inbound{step + rttSteps, result.error().correctTo.x});
                }
                (void)zoneB.ApplyRequestWithin(nullptr);
            }
            EXPECT_TRUE(inbox.empty()) << rttSteps;
            EXPECT_LE(correctionsFromB, 1) << rttSteps << ": 고리에 갇히지 않는다";
            EXPECT_EQ(zoneB.GetRejects(), 1u + static_cast<uint32_t>(correctionsFromB)) << rttSteps;
            EXPECT_FLOAT_EQ(zoneB.GetPosition().x, clientX) << rttSteps << ": 서버와 클라이언트가 같은 좌표";
        }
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

        ASSERT_TRUE(Send(3.0f, 0.0f, _t0 + 100ms)) << "보정 좌표를 되보낸다";
        EXPECT_TRUE(Send(4.0f, 0.0f, _t0 + 100ms)) << "보정 좌표에서 다시 걸으면 바로 받는다(연속 거절 없음)";
    }

    TEST_F(MoveRequestTest, RejectedMoveDoesNotSpendTheBudget)
    {
        ASSERT_TRUE(Send(0.0f, 0.0f, _t0));
        const float before = _move.GetBudgetForTest();
        ASSERT_FALSE(Send(Cap() + 1.0f, 0.0f, _t0));
        EXPECT_FLOAT_EQ(_move.GetBudgetForTest(), before);
        ASSERT_TRUE(Send(0.0f, 0.0f, _t0)) << "보정 좌표에서 다시(기다림 끝)";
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
        EXPECT_EQ(_move.GetRejectStats().dropped, 3u);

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

        ASSERT_TRUE(Send(9.99f, 0.0f, _t0 + 2100ms)) << "보정 좌표를 되보낸다";
        EXPECT_TRUE(Send(9.99f - 1.5f, 0.0f, _t0 + 2100ms)) << "묶인 좌표에서 1.5";
    }

    TEST_F(MoveRequestTest, DeadIsNeitherCountedNorLogged)
    {
        const auto result = Send(1.0f, 0.0f, _t0, true);
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error().reason, EMoveReject::Dead);
        EXPECT_FALSE(result.error().log);
        EXPECT_EQ(_move.GetRejects(), 0u);
        EXPECT_EQ(_move.GetRejectStats().dropped, 0u) << "보정 기다림이 아니다";
    }

    TEST_F(MoveRequestTest, RestoredRejectsKeepCountingAcrossZones)
    {
        _move.RestoreRejects(9);
        const auto result = Send(_limits.maxMoveStep * 2, 0.0f, _t0);
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error().rejects, 10u);
    }

    // 퇴장 Info 줄은 이 존에서 생긴 것이 있을 때만, 넘겨받은 몫과 나눠 남긴다(존마다 ZoneRejects 를 더해도 중복이 없게).
    TEST_F(MoveRequestTest, LeaveStatsSplitTheCarriedRejectsFromThisZones)
    {
        _move.RestoreRejects(5);
        auto stats = _move.GetRejectStats();
        EXPECT_EQ(stats.InZone(), 0u);
        EXPECT_FALSE(stats.HasZoneActivity()) << "넘겨받은 누적만이면 이 존의 퇴장 줄은 없다";

        ASSERT_FALSE(Send(_limits.maxMoveStep * 2, 0.0f, _t0));
        ASSERT_FALSE(Send(_limits.maxMoveStep * 2, 0.0f, _t0 + 50ms));   // 기다림 중: 버림
        stats = _move.GetRejectStats();
        EXPECT_EQ(stats.rejects, 6u) << "새 존으로 넘길 값";
        EXPECT_EQ(stats.carried, 5u);
        EXPECT_EQ(stats.InZone(), 1u);
        EXPECT_EQ(stats.dropped, 1u);
        EXPECT_TRUE(stats.HasZoneActivity());

        MoveComponent next{0.0f, 0.0f};   // 다음 존: 넘겨받은 6 만으로는 남기지 않는다
        next.RestoreRejects(stats.rejects);
        EXPECT_FALSE(next.GetRejectStats().HasZoneActivity());
    }
}
