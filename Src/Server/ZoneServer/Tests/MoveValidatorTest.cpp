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

    // 기사(classes.csv)
    constexpr float kSpeed = 30.0f;
    // 기본값(zone.cfg 와 같아야 한다)
    const ZoneLimits kLimits{};

    [[nodiscard]] float Cap(const ZoneLimits& limits = kLimits)
    {
        return kSpeed * limits.moveSpeedTolerance * limits.moveBudgetMaxSec;
    }

    constexpr WorldBounds kWorld{0.0f, 400.0f, 0.0f, 200.0f};

    [[nodiscard]] std::expected<float, EMoveReject> Check(const Position from, const Position to, const float budget,
                                                          const bool isDead = false, const WorldBounds world = {})
    {
        auto limits = kLimits;
        limits.world = world;
        return MoveValidator::Validate(MoveValidator::Input{.isDead = isDead, .from = from, .to = to, .budget = budget},
                                       limits);
    }

    // ── 이유별 거절 ───────────────────────────────────────────────────────────

    TEST(MoveValidatorTest, EachCheckRejectsWithItsOwnReason)
    {
        constexpr Position kFrom{10.0f, 10.0f};
        constexpr float kNan = std::numeric_limits<float>::quiet_NaN();
        constexpr float kInf = std::numeric_limits<float>::infinity();

        EXPECT_EQ(Check(kFrom, {11.0f, 10.0f}, 100.0f, true).error(), EMoveReject::Dead);
        EXPECT_EQ(Check(kFrom, {kNan, 10.0f}, 100.0f).error(), EMoveReject::NotFinite);
        EXPECT_EQ(Check(kFrom, {10.0f, kInf}, 100.0f).error(), EMoveReject::NotFinite);
        EXPECT_EQ(Check(kFrom, {10.0f + kLimits.maxMoveStep + 1.0f, 10.0f}, 1'000.0f).error(), EMoveReject::TooFar)
            << "예산이 넉넉해도 한 번에 max_step 을 넘을 수 없다";
        EXPECT_EQ(Check(kFrom, {15.0f, 10.0f}, 4.9f).error(), EMoveReject::TooFast);
        EXPECT_EQ(Check(kFrom, {-0.5f, 10.0f}, 100.0f, false, kWorld).error(), EMoveReject::OutOfWorld);
        EXPECT_EQ(Check(kFrom, {10.0f, 200.0f}, 100.0f, false, kWorld).error(), EMoveReject::OutOfWorld) << "끝은 반열린 구간";
        EXPECT_TRUE(Check(kFrom, {0.0f, 10.0f}, 1'000.0f, false, kWorld)) << "왼쪽 끝은 안";

        const auto ok = Check(kFrom, {13.0f, 14.0f}, 5.0f);
        ASSERT_TRUE(ok);
        EXPECT_FLOAT_EQ(*ok, 5.0f) << "통과하면 깎을 거리(3-4-5)를 돌려준다";
    }

    // 앞 단락이 먼저다: 쓰러진 사람의 NaN 은 Dead(세지 않는 이유)다.
    TEST(MoveValidatorTest, ChecksRunInOrder)
    {
        constexpr float kNan = std::numeric_limits<float>::quiet_NaN();
        EXPECT_EQ(Check({0, 0}, {kNan, kNan}, 0.0f, true).error(), EMoveReject::Dead);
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
        [[nodiscard]] std::expected<void, MoveComponent::MoveRejection> Send(const float x, const float y,
                                                                             const Clock::time_point at,
                                                                             const bool isDead = false)
        {
            return _move.TryRequestMove(
                MoveComponent::MoveRequest{.to = {x, y}, .isDead = isDead, .moveSpeed = kSpeed, .now = at}, _limits);
        }

        // 클라이언트처럼 일정한 속도로 걷는다: 0.05초마다 speed x 0.05. 받은 시각은 at(i) 가 정한다. 보낸 보정 수를 돌려준다.
        template <typename TArrival>
        int32_t Walk(const int32_t steps, const float speed, TArrival&& at)
        {
            int32_t corrections = 0;
            for (int32_t i = 1; i <= steps; ++i)
            {
                _x += speed * 0.05f;
                if (const auto result = Send(_x, 0.0f, at(i)); !result && !result.error().isSilent)
                {
                    ++corrections;
                    // 보정이 곧바로 닿은 클라이언트
                    _x = result.error().correctTo.x;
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
                EXPECT_TRUE(!late && late.error().isSilent) << k;
            }
        }

        ZoneLimits _limits{};
        MoveMarks _moveMarks;
        MoveComponent _move{0.0f, 0.0f, _moveMarks};
        float _x{};
        Clock::time_point _t0 = Clock::now();
    };

    TEST_F(MoveRequestTest, SteadyWalkAtClassSpeedIsNeverRejected)
    {
        EXPECT_EQ(Walk(600, kSpeed, [this](const int32_t i) { return _t0 + i * 50ms; }), 0) << "30초";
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
        // 2초 동안 경계(10)를 넘어 30 만큼
        for (int32_t i = 1; i <= 40; ++i)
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

    // 존 이동 대기 중 떠나는 존(A)이 보낸 보정은 새 존(B)의 기다림으로 넘어가지 않는다(와이어에 싣지 않는다). B 에서 늦게 닿은
    // 보정 좌표를 바로 다시 보내면, B 가 받아들이거나(뒤로 점프, 양쪽 같은 좌표) B 의 보정 한 번으로 끝나고 고리에 갇히지 않는다.
    TEST_F(MoveRequestTest, CorrectionFromTheZoneBeingLeftSettlesInTheNewZoneWithAtMostOneMoreCorrection)
    {
        for (const int32_t rttSteps : {6, 20})
        {
            MoveMarks zoneAMarks;
            MoveComponent zoneA{60.0f, 0.0f, zoneAMarks};
            const auto sendTo = [this](MoveComponent& move, const float x, const Clock::time_point at)
            {
                return move.TryRequestMove(MoveComponent::MoveRequest{.to = {x, 0.0f}, .moveSpeed = kSpeed, .now = at},
                                           _limits);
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
            constexpr float kHead = 100.5f;
            clientX += 4.0f;
            const auto fromA = sendTo(zoneA, clientX, _t0 + 7 * 50ms);
            ASSERT_FALSE(fromA);
            ASSERT_FALSE(fromA.error().isSilent);
            ASSERT_FLOAT_EQ(fromA.error().correctTo.x, 105.0f);

            // B: 입장 기준 좌표는 kHead, 누적은 이어 센다. 보정이 클라이언트에 닿는 것은 A 가 보낸 뒤 RTT.
            MoveMarks zoneBMarks;
            MoveComponent zoneB{kHead, 0.0f, zoneBMarks};
            zoneB.RestoreRejects(zoneA.GetRejects());
            struct Inbound
            {
                int32_t step;
                float to;
            };
            std::vector<Inbound> inboxMoves{{7 + rttSteps, fromA.error().correctTo.x}};
            int32_t correctionsFromB = 0;
            for (int32_t step = 8; step <= 8 + rttSteps * 3 + 40; ++step)
            {
                const auto at = _t0 + step * 50ms;
                std::vector<Inbound> sentMoves;
                for (auto it = inboxMoves.begin(); it != inboxMoves.end();)
                {
                    if (it->step > step)
                    {
                        ++it;
                        continue;
                    }
                    clientX = it->to;
                    it = inboxMoves.erase(it);
                    if (const auto echo = sendTo(zoneB, clientX, at); !echo && !echo.error().isSilent)
                    {
                        ++correctionsFromB;
                        sentMoves.push_back(Inbound{step + rttSteps, echo.error().correctTo.x});
                    }
                }
                inboxMoves.insert(inboxMoves.end(), sentMoves.begin(), sentMoves.end());
                clientX += 1.5f;
                if (const auto result = sendTo(zoneB, clientX, at); !result && !result.error().isSilent)
                {
                    ++correctionsFromB;
                    inboxMoves.push_back(Inbound{step + rttSteps, result.error().correctTo.x});
                }
                (void)zoneB.ApplyRequestWithin(nullptr);
            }
            EXPECT_TRUE(inboxMoves.empty()) << rttSteps;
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

    // ── 거절 집계·로그 줄이기 ──────────────────────────────────────────────────

}
