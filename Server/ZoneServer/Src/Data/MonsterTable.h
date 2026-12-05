#pragma once

#include "Monster/MonsterAiComponent.h"

#include "Server/Common/Src/Ids.h"

namespace Core
{
    class CsvFile;
}

class ZoneTable;

// 몬스터 데이터 테이블 두 장. 서버와 클라이언트가 **같은 파일**을 읽는다(클라이언트는 id 로 이름·모델·키를 고른다).
//
//   Data/monsters.csv  -- 종류마다 한 줄: id, 수치(hp·speed·aggro·leash), 공격(range·cooldown_ms·damage), 드롭(gold·drop_item)
//   Data/spawns.csv    -- 존마다 무엇을 몇 마리: zone(zones.csv 의 id), monster(monsters.csv 의 id), count
//
// 서버가 안 쓰는 열(key·name·model·height)은 읽지 않는다. 틀린 값은 기동 때 던진다(CsvFile) -- 몬스터가 조용히 기본값으로
// 서 있는 것보다 "monsters.csv:5 hp 0 은 1~100000 밖이다" 로 멈추는 편이 낫다.
//
// 읽고 나면 바뀌지 않는다. MonsterSpawner 가 행의 주소를 들고 있으므로 테이블은 존보다 오래 산다(ZoneApp 이 소유).
class MonsterTable final
{
public:
    // spawns.csv 의 존은 zones 에 있어야 한다(없으면 던진다). zones 는 읽을 때만 보고 들고 있지 않는다.
    [[nodiscard]] static MonsterTable Load(const std::string& monstersPath, const std::string& spawnsPath, const ZoneTable& zones);
    [[nodiscard]] static MonsterTable Parse(const std::string_view monstersCsv, const std::string_view spawnsCsv,
                                            const ZoneTable& zones);

    MonsterTable(MonsterTable&&) noexcept = default;
    MonsterTable& operator=(MonsterTable&&) noexcept = default;
    MonsterTable(const MonsterTable&) = delete;
    MonsterTable& operator=(const MonsterTable&) = delete;

    [[nodiscard]] const MonsterSpec* Find(const Common::MonsterTemplateId id) const noexcept;
    [[nodiscard]] size_t GetMonsterCount() const noexcept { return _monsters.size(); }

    // 그 존에 세울 몬스터를 세울 순서대로. 여러 종류면 번갈아 섞는다(spawns.csv 에 고블린 6, 구울 4 면
    // 고블린, 구울, 고블린, 구울, ... 고블린, 고블린) -- 존을 격자로 채울 때 한 종류가 한쪽에 몰리지 않는다.
    [[nodiscard]] std::vector<const MonsterSpec*> SpawnListFor(const Common::ZoneId zoneId) const;

    // 존 하나에 세울 수 있는 최대 수. 넘으면 입장 지점이 몬스터로 덮인다.
    static constexpr int64_t kMaxPerZone = 64;

private:
    MonsterTable() = default;

    [[nodiscard]] static MonsterTable Build(const Core::CsvFile& monsters, const Core::CsvFile& spawns, const ZoneTable& zones);

    struct SpawnRow
    {
        Common::ZoneId zoneId{};
        const MonsterSpec* spec{};
        int32_t count{};
    };

    // id 순서로 정렬된 행. 주소가 바뀌면 안 되므로 읽은 뒤에는 늘리지 않는다(unique_ptr 배열과 같은 용도).
    std::vector<MonsterSpec> _monsters;
    std::vector<SpawnRow> _spawns;
};
