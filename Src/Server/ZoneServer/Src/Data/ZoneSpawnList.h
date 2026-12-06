#pragma once

#include "Monster/MonsterAiComponent.h"

#include "Server/Common/Src/Ids.h"

// 존 하나에 세울 몬스터(spawns.csv 를 존마다 모아 가공한 것, SpawnTable 의 공개 타입). GetGameData().Get<ZoneSpawnList>(zoneId).
// 줄이 하나도 없는 존이면 nullptr(몬스터 없이 뜬다). 표 읽기는 생성된 SpawnTable(Shared/Schema/game-data.yml), 가공은 Data/SpawnTable.cpp.
//
//   존마다 무엇을 몇 마리: zone(zones.csv 의 id), monster(monsters.csv 의 id), count. 존 하나 합계는 zones.csv max_monsters 까지
//                (zone.cfg spawn.scale 이 1 보다 크면 배수를 곱하고 상한은 보지 않는다 -- BuildZoneSpawnList)
//   x·y(열이 없거나 비면 격자 배치): 존 안의 정해진 자리(존 왼쪽 아래에서 잰 거리). count 가 1 이면 그 자리에 한 마리
//   radius(열이 없거나 비면 0): x·y 줄의 count 가 1 보다 크면 있어야 한다 -- 그 점 둘레 반지름 radius 원 위에 고르게 count 마리(몰이 스폰,
//                Docs/farming.html). 모든 자리가 존 안이어야 한다
//   respawn_ms(열이 없거나 비면 기본 5초): x·y 줄만. 그 자리의 다시 서기까지(시체 3초가 지난 뒤부터)
struct ZoneSpawnList
{
    using Key = Common::ZoneId;

    Common::ZoneId zoneId{};

    // 세울 순서대로. 여러 종류면 번갈아 섞는다(spawns.csv 에 고블린 6, 구울 4 면 고블린, 구울, 고블린, 구울, ... 고블린, 고블린)
    // -- 존을 격자로 채울 때 한 종류가 한쪽에 몰리지 않는다. 행은 MonsterTable 의 것이다.
    std::vector<const MonsterSpec*> monsters;

    // 정해진 자리에 세우는 것(x·y 를 적은 줄). offset 은 존 왼쪽 아래(xMin, yMin)에서 잰 거리다.
    // 경계 바로 옆에 테스트 몹을 세우는 데 쓴다(격자 배치로는 경계 옆에 서지 않는다). 몰이 줄(count > 1 + radius)은 그 점 둘레 원 위에
    // count 마리로 펼쳐 한 마리씩 들어 있다. respawn 이 있으면 그 자리는 기본(5초) 대신 이만큼 뒤에 다시 선다.
    struct Fixed
    {
        const MonsterSpec* spec{};
        Common::Position offset{};
        std::optional<std::chrono::milliseconds> respawn;
    };
    std::vector<Fixed> fixed;
};

class GameData;
struct SpawnRow;

// spawns.csv 줄(rows) 중 그 존 것으로 세울 목록을 만든다. SpawnTable::PostLoad 가 배수 1로 모든 존을, ZoneApp 이 zone.cfg spawn.scale 이
// 1 보다 크면 그 배수로 맡은 존을 다시 만든다(GameData 는 읽은 뒤 바뀌지 않으므로 배수 목록은 존 생성 때 한 번 쓰고 버린다).
//   scale  격자 줄의 count 와 원 둘레 줄(count 2 이상)의 count 에 곱한다. 한 점 자리(count 1)는 곱하지 않는다(원 위 자리는 늘어난 수로 다시 고르게 편다)
//          1 이면 존 합계가 zones.csv max_monsters 를 넘을 때 던지고, 1 보다 크면 보지 않는다(데모·부하용, 부르는 쪽이 경고)
//   where  rows[index] 의 위치 문구("spawns.csv:3"). 자리가 존 밖이면 그 문구와 함께 던진다
[[nodiscard]] ZoneSpawnList BuildZoneSpawnList(const GameData& data, std::span<const SpawnRow> rows, Common::ZoneId zoneId,
                                               int32_t scale, const std::function<std::string(size_t)>& where);
