#pragma once

#include "Monster/MonsterAiComponent.h"

#include "Server/Common/Src/Ids.h"

// 줄이 하나도 없는 존이면 nullptr(몬스터 없이 뜬다). 열의 뜻은 Shared/Schema/game-data.yml 의 spawns 표.
struct ZoneSpawnList
{
    using Key = Common::ZoneId;

    Common::ZoneId zoneId{};

    // 여러 종류면 번갈아 섞는다: 존을 격자로 채울 때 한 종류가 한쪽에 몰리지 않게.
    std::vector<const MonsterSpec*> monsters;

    // x·y 를 적은 줄. offset 은 존 왼쪽 아래(xMin, yMin) 기준이다. 몰이 줄(count > 1 + radius)은 원 위 자리로 펼쳐 한 마리씩 든다.
    struct Fixed
    {
        const MonsterSpec* spec{};
        Common::Position offset{};
        // 시체가 사라진 뒤부터 센다
        std::optional<std::chrono::milliseconds> respawn;
        // 없으면 기본(MonsterSpawner::Timing)
        std::optional<std::chrono::milliseconds> corpse;
    };
    std::vector<Fixed> fixedSpawns;
};

class GameData;
struct SpawnRow;

// SpawnTable::PostLoad 가 배수 1로 모든 존을, ZoneApp 이 spawn.scale 이 1 보다 크면 맡은 존을 다시 만든다(GameData 는 바뀌지 않으므로
// 배수 목록은 존 생성 때 한 번 쓰고 버린다). scale 은 한 점 자리(count 1)에 곱하지 않고, 1 보다 크면 max_monsters 를 보지 않는다.
[[nodiscard]] ZoneSpawnList BuildZoneSpawnList(const GameData& data, std::span<const SpawnRow> rows,
                                               Common::ZoneId zoneId, int32_t scale,
                                               const std::function<std::string(size_t)>& where);
