#pragma once

#include "App/ZoneDef.h"

#include "Server/Core/Src/Pipeline/Types.h"
#include "Server/Common/Gen/Limit.h"

struct ZoneConfig
{
    // 이 프로세스가 담당하는 존 목록 -- 리스트 길이만큼 이 프로세스가 존을 동시에 호스팅한다.
    std::vector<ZoneDef> zones;

    std::string worldHost{"127.0.0.1"};
    uint16_t worldPort{9200};

    // 소켓 I/O 전용 스레드. 게임 로직을 하지 않고 바이트만 옮긴다.
    size_t ioThreadCount{2};

    // 프레임 본문 상한(바이트, packet.max_body_bytes). World 링크 양방향과 팬아웃 프레임(BroadcastProcessor)에 쓴다.
    // 최소 Common::kMaxFrameBodyBytes(ZoneConfig.cpp 주석).
    uint32_t maxBodyBytes{static_cast<uint32_t>(Common::kMaxFrameBodyBytes)};

    // ── 레인 크기 ─────────────────────────────────────────────────────────────
    // 레인마다 크기를 정하는 기준이 다르다. 근거는 Src/Server/Config/zone.cfg 주석.

    // LB -- owner 가 링크의 zoneId 라 **존 수가 곧 상한**이다. 더 줘도 안 갈린다.
    size_t lbThreadCount{2};

    // BASIC -- owner 가 playerId 라 늘린 만큼 실제로 갈린다. 콘텐츠 처리가 전부 여기 있다.
    size_t basicThreadCount{8};

    // BROADCAST -- owner 가 zoneId 라 **존 수가 곧 상한**이다.
    size_t broadcastThreadCount{4};

    // TICK 은 설정에서 받지 않는다 -- 존 수에서 계산된다(ProcessorIds.h TickLaneCount).
    // 값을 두 군데 적으면 갈리고, 갈리면 주인과 레인의 1:1이 깨진다.

    // ── 주기 ──────────────────────────────────────────────────────────────────
    std::chrono::milliseconds tickInterval{50};

    // 팬아웃 함을 비우는 주기. 짧을수록 체감 지연이 줄고, 길수록 소켓에 쓰는 횟수가 준다.
    std::chrono::milliseconds fanoutFlushInterval{10};

    std::chrono::milliseconds statsDumpInterval{10000};

    // 부하 측정 지표 주기(intervals.perf_ms, README "부하 측정"). 0 = 끔(기본), 켜면 100~60000(Core::kMinPerfInterval~kMaxPerfInterval). 켜면 [Perf] 줄을 이 주기로 남기고(10초 통계는 띄우지 않는다 --
    // 같은 히스토그램을 비우며 읽는다) 할당 계수기도 켠다.
    std::chrono::milliseconds perfInterval{0};
    // 할당 계수기(perf.count_allocs, 1 기본). perf_ms 가 0 이면 이 값과 상관없이 끈다. 0 이면 [Perf] 줄은 찍되 위치별 할당은 세지 않는다
    // (계수기 자체의 비용을 빼고 재고 싶을 때).
    bool countAllocs{true};

    // 시야 Far(5x5 테두리)에 이동을 몇 틱에 한 번 보낼지. 4 = 200ms(틱 50ms 기준). 1 이면 Near 와 같다.
    uint32_t farMoveTicks{4};

    // 데이터 테이블(GameData: zones·monsters·spawns·classes·skills·levels.csv) 폴더. 빌드가 저장소 Shared/Data/ 를 실행 파일 옆 data/ 로 복사한다(Src/Server/Config/ → config/ 와 같다).
    std::string dataDir{"data"};

    // 고스트(경계 너머 보이기)를 옆 존에 넘기는 길. World = World 를 거친다(경로 A). Off = 보내지 않는다(비교용).
    enum class EGhostRoute : uint8_t
    {
        Off,
        World,
    };
    EGhostRoute ghostRoute{EGhostRoute::World};

    // 처치 즉시 지급(loot.kill_grant = all | reflect | off). 기본 all -- 플레이어가 죽인 몬스터의 룻을 바로 넣는다(Docs/farming.html).
    EKillLootGrant killLootGrant{EKillLootGrant::All};

    // 몬스터 배수(spawn.scale, 1~100). spawns.csv 의 마리 수(격자 줄, 원 둘레 줄)에 곱한다. 한 점 자리(count 1)는 그대로.
    // 1 보다 크면 존의 max_monsters 검사를 건너뛴다(데모·부하용, 입장 지점이 덮일 수 있다).
    int32_t spawnScale{1};

    // 요청 하나·모델 하나의 상한(move.max_step·mail.max_count·bag.max_stack·mail.duration_*). 기본값은 ZoneLimits 에 있다.
    ZoneLimits limits{};
};

// 설정 파일을 읽어 ZoneConfig 하나를 만든다. 담당 존 목록은 실행 인자에서 오므로 받아서 옮긴다.
//
// **기본값은 위 구조체에만 적는다** -- 읽는 쪽이 구조체의 현재 값을 그대로
// fallback 으로 넘기므로, 기본값이 두 군데에 적혀 갈리는 일이 없다.
// 없는 키는 기본값, 틀린 값(정수가 아니거나 범위 밖)은 예외로 기동을 멈춘다(ConfigFile::GetInt64).
// 오타 키는 WarnUnusedKeys 가 알린다.
[[nodiscard]] ZoneConfig LoadConfig(const std::string& path, std::vector<ZoneDef> zones);
