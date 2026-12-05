#pragma once

#include "Monster/MonsterAiComponent.h"

#include "Server/Common/Src/Ids.h"

namespace Core
{
    class CsvFile;
}

class GameData;

// 존 하나에 세울 몬스터(spawns.csv 를 존마다 모아 가공한 것). GetGameData().Get<ZoneSpawnList>(zoneId).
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

// 배치 테이블 Data/spawns.csv. 서버만 읽는다.
//
//   존마다 무엇을 몇 마리: zone(zones.csv 의 id), monster(monsters.csv 의 id), count
//   x·y(열이 없거나 비면 격자 배치): 존 안의 정해진 자리(존 왼쪽 아래에서 잰 거리). count 가 1 이면 그 자리에 한 마리
//   radius(열이 없거나 비면 0): x·y 줄의 count 가 1 보다 크면 있어야 한다 -- 그 점 둘레 반지름 radius 원 위에 고르게 count 마리(몰이 스폰,
//                Docs/farming.html). 모든 자리가 존 안이어야 한다
//   respawn_ms(열이 없거나 비면 기본 5초): x·y 줄만. 그 자리의 다시 서기까지(시체 3초가 지난 뒤부터)
//
// Load     : 줄마다 형식·범위(번호만 읽어 둔다)
// PostLoad : 표 사이 검사 -- 존은 zones.csv 에, 몬스터는 monsters.csv 에 있어야 하고, 존 하나 합계가 kMaxPerZone 이하.
//            2차 가공 -- 몬스터 id 를 MonsterTable 행 주소로 잇고, 존마다 세울 순서(ZoneSpawnList)를 미리 만든다.
class SpawnTable final
{
public:
    void Load(const Core::CsvFile& file);
    void PostLoad(const GameData& data);

    // 줄이 하나도 없는 존이면 nullptr(몬스터 없이 뜬다).
    [[nodiscard]] const ZoneSpawnList* Find(const Common::ZoneId zoneId) const noexcept;
    [[nodiscard]] std::span<const ZoneSpawnList> All() const noexcept { return _lists; }

    // 존 하나에 세울 수 있는 최대 수. 넘으면 입장 지점이 몬스터로 덮인다.
    static constexpr int64_t kMaxPerZone = 64;

private:
    struct Row
    {
        Common::ZoneId zoneId{};
        Common::MonsterTemplateId monsterId{};
        int32_t count{};
        std::optional<Common::Position> offset;   // 정해진 자리(x·y). 없으면 격자 배치
        float radius{};                           // 몰이 스폰 반지름(x·y + count > 1)
        std::optional<std::chrono::milliseconds> respawn;   // 정해진 자리의 다시 서기(없으면 MonsterSpawner 기본)
        std::string where;   // "spawns.csv:3" -- PostLoad 의 오류 메시지용
    };

    std::vector<Row> _rows;              // Load 가 채운다
    std::vector<ZoneSpawnList> _lists;   // PostLoad 가 만든다. 처음 나온 존 순서
};
