#pragma once

#include "App/ZoneConfig.h"
#include "Handler/W2ZHandler.h"
#include "Zone/Zone.h"

#include "Server/Core/Src/Console/ShutdownSignal.h"
#include "Server/Core/Src/Network/Service.h"
#include "Server/Core/Src/Network/SessionHolder.h"
#include "Server/Core/Src/Pipeline/ProducerHolder.h"
#include "Server/Core/Src/Metrics/ServerMetrics.h"
#include "Server/Core/Src/Thread/WorkerPool.h"

class TimerProcessor;
struct ZoneLaneTarget;
struct ZoneSpawnList;

class GameData;

// 월드 경계는 zones.csv 전체에서만 만든다(생성자를 막았다): 이 프로세스가 맡은 존(config.zones)으로 만들면
// 옆 프로세스 쪽 변까지 월드 끝이 되어 고스트 띠에서 빠진다.
class WorldOfAllZones
{
public:
    [[nodiscard]] static WorldOfAllZones From(const GameData& data) noexcept;

    [[nodiscard]] const WorldBounds& Bounds() const noexcept { return _bounds; }

private:
    explicit WorldOfAllZones(const WorldBounds& bounds) noexcept : _bounds(bounds) {}

    WorldBounds _bounds;
};

// ZoneApp 이 존마다 부르는 설정 걸기(테스트도 같은 함수를 부른다).
void ConfigureZone(Zone& zone, const ZoneConfig& config, const WorldOfAllZones& world);

// 레인 다섯의 주인이 서로 다르다(소켓은 담당 존마다 World 링크 하나):
//   LB = 링크의 zoneId(봉투)  BASIC = playerId(판단·입퇴장·콘텐츠)  TICK = 존 서수(적분·경계, 해시를 끄는 유일한 레인)
//   BROADCAST = zoneId(팬아웃)  TIMER = 고정 상수(만기 판정만)
class ZoneApp
{
public:
    explicit ZoneApp(ZoneConfig config);
    ~ZoneApp();

    void Run();
    void Stop();

private:
    // worldLink 를 unique_ptr 로 드는 이유: Zone·W2ZHandler·처리기들이 참조로 들어 vector 가 재할당돼도 주소가 그대로여야 한다.
    struct ZoneRuntime
    {
        Core::SessionHolder::UPtr worldLink;
        Zone::SPtr zone;
        W2ZHandler::UPtr handler;
    };

    struct ZoneProducers
    {
        Core::MessageProducer* lb{};
        Core::MessageProducer* basic{};
        Core::MessageProducer* tick{};
        Core::MessageProducer* broadcast{};
    };

    void InitProducerLanes(Core::ProducerHolder& producerHolder, size_t zoneCount) const;
    void InitProducers();
    [[nodiscard]] ZoneRuntime CreateZoneRuntime(const ZoneDef& def, const WorldOfAllZones& world) const;
    void SpawnZoneMonsters(Zone& zone, const ZoneDef& def) const;
    [[nodiscard]] ZoneSpawnList BuildScaledSpawnList(const ZoneDef& def) const;
    [[nodiscard]] ZoneLaneTarget AddZoneLanes(const ZoneRuntime& runtime, const ZoneDef& def, size_t ordinal,
                                              const ZoneProducers& producers) const;
    void LogLaneAssignment(const ZoneDef& def, const ZoneLaneTarget& target, size_t zoneCount) const;

    void StartServices();
    void StartMetrics();
    [[nodiscard]] std::string ZoneIdList() const;
    void LogStarted() const;
    void StopServices();

    ZoneConfig _config;

    // _zones 보다 먼저 선언해 나중에 소멸한다: 존이 raw 포인터로 든다.
    Core::WorkerPool::UPtr _unitTickPool;

    Core::Service _network;

    std::vector<ZoneRuntime> _zones;

    // 소유는 TIMER 레인이다.
    TimerProcessor* _timerProcessor{nullptr};

    // 자기 스레드("Perf")가 위 멤버를 부르므로 그보다 뒤에 선언해 먼저 멈춘다(소멸자가 스레드를 기다린다).
    Core::ServerMetrics _metrics;

    // Stop() 은 시그널 스레드에서 깨우기만 한다: Run() 이 레인과 송신을 비운 뒤에 네트워크를 멈추게.
    std::mutex _stopMutex;
    std::condition_variable _stopCondition;
    bool _isStopRequested{false};

    // 마지막 멤버여야 한다: 가장 먼저 소멸하며 도는 Ctrl+C 콜백을 기다리므로 콜백이 만지는 위 멤버가 그동안 살아 있다.
    Core::ShutdownSignal _shutdownSignal;
};
