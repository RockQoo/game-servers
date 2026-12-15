#pragma once

#include "Server/Common/Src/Ids.h"

// 설정(ZoneConfig)과 존(Zone::SetKillLootGrant)이 같이 쓰는 값이라 가벼운 이 헤더에 둔다.
enum class EKillLootGrant : uint8_t
{
    // 바닥에만(줍기)
    Off,
    // 반사 처치로 죽인 것만
    Reflect,
    All,
};

// 월드 = zones.csv 격자 전체. 기본은 끝이 없다(검사 안 함).
struct WorldBounds
{
    float xMin{-std::numeric_limits<float>::infinity()};
    float xMax{std::numeric_limits<float>::infinity()};
    float yMin{-std::numeric_limits<float>::infinity()};
    float yMax{std::numeric_limits<float>::infinity()};

    // 존과 같은 반열린 구간이다: 월드 안이면 어느 존인가가 반드시 맡는다.
    [[nodiscard]] constexpr bool Contains(const float x, const float y) const noexcept
    {
        return x >= xMin && x < xMax && y >= yMin && y < yMax;
    }
};

// 기본값은 여기에만 적는다: 설정을 읽는 쪽이 이 값을 그대로 fallback 으로 넘기고, 존과 테스트도 이 값으로 돈다(CodeGenSnapshotTest).
struct ZoneLimits
{
    static constexpr float kDefaultMaxMoveStep = 100.0f;
    static constexpr float kDefaultMoveSpeedTolerance = 1.2f;
    static constexpr size_t kDefaultMaxMailCount = 100;
    static constexpr int32_t kDefaultMaxItemStack = 999;
    static constexpr int32_t kDefaultRegenIntervalMs = 3000;
    static constexpr int32_t kDefaultChatBurst = 5;
    // 1년
    static constexpr int64_t kDefaultMailDurationMaxSec = 365LL * 24 * 60 * 60;

    // 존 한 변(200)의 절반이라 한 번에 존 하나를 건너뛰지 못한다.
    float maxMoveStep{kDefaultMaxMoveStep};

    // 이동 예산(MoveBudget): 초당 직업 이동 속도 x moveSpeedTolerance 만큼 쌓이고, moveBudgetMaxSec 초치에서 멈춘다.
    // 1 보다 커야 받는 시각의 흔들림을 덮는다. 값은 StressBot 측정으로 정했다(zone.cfg 주석).
    float moveSpeedTolerance{kDefaultMoveSpeedTolerance};
    float moveBudgetMaxSec{1.0f};

    // 설정이 아니라 zones.csv 에서 온다(ZoneApp 이 WorldBoundsOf 로 채운다). 밖으로의 이동을 받으면 대상 존이 없어
    // World 가 원래 존으로 되돌리는 왕복(입장 통지·전체 시야 재전송)을 걸음마다 시킬 수 있다.
    WorldBounds world{};

    // 함정: 이것만으로는 프레임 상한을 못 지킨다(꽉 찬 우편 1180 바이트, 888 통 넘게 올리면 넘는다). 그래서 World 가
    // W2ZEnterZone 을 만들 때 바이트 예산으로 한 번 더 자른다(FitMailsInFrame).
    size_t maxMailCount{kDefaultMaxMailCount};

    // 묶음이 가득 차면 같은 종류라도 새 묶음(새 itemId)을 만든다.
    int32_t maxItemStack{kDefaultMaxItemStack};

    // HP·MP 자연 회복 주기. 0 = 끔. 한 번에 차는 양은 직업 표(classes.csv hp_regen·mp_regen).
    int64_t regenIntervalMs{kDefaultRegenIntervalMs};

    // 사람마다 채팅 토큰(Player::TakeChatToken): 초당 쌓이는 수와 한 번에 몰아 보낼 수 있는 수. 넘는 채팅은 버린다.
    int64_t chatRatePerSec{2};
    int64_t chatBurst{kDefaultChatBurst};

    // 클라이언트 값을 현재 시각에 그대로 더하므로, 하한이 없으면 만들자마자 만료되는 우편이, 상한이 없으면 int64 오버플로가 생긴다.
    int64_t mailDurationMinSec{1};
    int64_t mailDurationMaxSec{kDefaultMailDurationMaxSec};

    [[nodiscard]] constexpr bool IsValidMailDuration(const int64_t durationSec) const noexcept
    {
        return durationSec >= mailDurationMinSec && durationSec <= mailDurationMaxSec;
    }
};

// 좌표 범위는 Shared/Data/zones.csv(ZoneTable)에서, 채널은 실행 인자에서 온다.
// 필드를 나열하지 않고 통째로 넘기는 이유: zones.csv 에 열이 늘어도 받는 쪽 시그니처를 고치지 않게.
struct ZoneDef
{
    // GetGameData().Get<ZoneDef>(zoneId)
    using Key = Common::ZoneId;

    Common::ZoneId zoneId;
    float xMin;
    float xMax;
    float yMin;
    float yMax;

    // 한 프로세스의 존은 모두 같은 채널이다(--channel=N).
    Common::ChannelId channel{Common::kFirstChannel};

    [[nodiscard]] constexpr bool Contains(const float x, const float y) const noexcept
    {
        return x >= xMin && x < xMax && y >= yMin && y < yMax;
    }
};

[[nodiscard]] inline WorldBounds WorldBoundsOf(const std::span<const ZoneDef> zones) noexcept
{
    if (zones.empty())
    {
        return WorldBounds{};
    }
    WorldBounds world{zones.front().xMin, zones.front().xMax, zones.front().yMin, zones.front().yMax};
    for (const auto& zone : zones)
    {
        world.xMin = std::min(world.xMin, zone.xMin);
        world.xMax = std::max(world.xMax, zone.xMax);
        world.yMin = std::min(world.yMin, zone.yMin);
        world.yMax = std::max(world.yMax, zone.yMax);
    }
    return world;
}
