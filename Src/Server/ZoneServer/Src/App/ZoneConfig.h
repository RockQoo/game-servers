#pragma once

#include "App/ZoneDef.h"

#include "Server/Core/Src/Base/EnumNames.h"
#include "Server/Core/Src/Pipeline/Types.h"
#include "Server/Common/Gen/Limit.h"

struct ZoneConfig
{
    static constexpr uint16_t kDefaultWorldPort = 9200;
    static constexpr size_t kDefaultBasicThreadCount = 8;
    static constexpr size_t kDefaultBroadcastThreadCount = 4;
    static constexpr size_t kDefaultUnitTickThreadCount = 4;
    static constexpr std::chrono::milliseconds kDefaultTickInterval{50};
    static constexpr std::chrono::milliseconds kDefaultFanoutFlushInterval{10};
    static constexpr std::chrono::milliseconds kDefaultStatsDumpInterval{10000};
    static constexpr uint32_t kDefaultFarMoveTicks = 4;

    std::vector<ZoneDef> zones;

    std::string worldHost{"127.0.0.1"};
    uint16_t worldPort{kDefaultWorldPort};

    size_t ioThreadCount{2};

    // 최소 Common::kMaxFrameBodyBytes(ZoneConfig.cpp 주석).
    uint32_t maxBodyBytes{static_cast<uint32_t>(Common::kMaxFrameBodyBytes)};

    // 레인마다 크기를 정하는 기준이 다르다. 근거는 Src/Server/Config/zone.cfg 주석.
    size_t lbThreadCount{2};
    size_t basicThreadCount{kDefaultBasicThreadCount};
    size_t broadcastThreadCount{kDefaultBroadcastThreadCount};
    // 유닛 병렬 틱 워커(프로세스에 한 벌, 담당 존의 TICK 레인이 같이 쓴다). 0 = TICK 레인 혼자. 근거는 zone.cfg 주석.
    size_t unitTickThreadCount{kDefaultUnitTickThreadCount};
    // TICK 은 설정에서 받지 않는다: 존 수에서 계산해야 주인(존 서수)과 레인이 1:1 로 맞는다(ProcessorIds.h TickLaneCount).

    std::chrono::milliseconds tickInterval{kDefaultTickInterval};
    std::chrono::milliseconds fanoutFlushInterval{kDefaultFanoutFlushInterval};
    std::chrono::milliseconds statsDumpInterval{kDefaultStatsDumpInterval};

    // 0 = 끔. 켜면 10초 통계는 띄우지 않는다: 같은 히스토그램을 비우며 읽는다.
    std::chrono::milliseconds perfInterval{0};
    // perf_ms 가 0 이면 이 값과 상관없이 끈다. 0 은 계수기 자체 비용을 빼고 잴 때.
    bool shouldCountAllocs{true};

    // 1 이면 Far 도 Near 처럼 매 틱 보낸다.
    uint32_t farMoveTicks{kDefaultFarMoveTicks};

    // 빌드가 저장소 Shared/Data/ 를 실행 파일 옆 data/ 로 복사한다.
    std::string dataDir{"data"};

    // Off 는 비교용이다(고스트를 보내지 않는다).
    enum class EGhostRoute : uint8_t
    {
        Off,
        World,
    };
    EGhostRoute ghostRoute{EGhostRoute::World};

    EKillLootGrant killLootGrant{EKillLootGrant::All};

    // 한 점 자리(count 1)에는 곱하지 않는다. 1 보다 크면 존의 max_monsters 검사를 건너뛴다(데모·부하용, 입장 지점이 덮일 수 있다).
    int32_t spawnScale{1};

    // 기본값은 ZoneLimits 에 있다.
    ZoneLimits limits{};
};

// 설정 값 이름(zone.cfg ghost.route·loot.kill_grant). 읽기와 기동 로그가 같이 본다.
inline constexpr std::array kGhostRouteNames{
    Core::EnumName{"off", ZoneConfig::EGhostRoute::Off},
    Core::EnumName{"world", ZoneConfig::EGhostRoute::World},
};
inline constexpr std::array kKillLootGrantNames{
    Core::EnumName{"off", EKillLootGrant::Off},
    Core::EnumName{"reflect", EKillLootGrant::Reflect},
    Core::EnumName{"all", EKillLootGrant::All},
};

// 기본값은 위 구조체에만 적는다: 읽는 쪽이 구조체의 현재 값을 그대로 fallback 으로 넘긴다.
[[nodiscard]] ZoneConfig LoadConfig(const std::string& path, std::vector<ZoneDef> zones);
