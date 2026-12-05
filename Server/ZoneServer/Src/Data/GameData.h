#pragma once

#include "Data/MonsterTable.h"
#include "Data/ZoneTable.h"

// 기동 전에 읽는 데이터 테이블(Data/*.csv) 모음. **서버가 뜨기 전에 전부 읽고 서로 맞는지 검사한다** -- 틀리면
// 파일:줄과 함께 던져 기동을 멈춘다(main 이 로그를 남기고 끝낸다). 조용히 기본값이나 빈 존으로 뜨는 것보다 낫다.
//
// 표 사이 참조는 읽는 순서로 검사한다: zones -> monsters -> spawns(존은 zones.csv 에, 몬스터는 monsters.csv 에 있어야 한다).
// 표를 늘리면 여기에 읽기 한 줄과 참조 검사를 더한다. CSV 를 읽는 서버는 모두 이 모양을 따른다(읽기 -> 검사 -> 서버 띄우기).
//
// 읽고 나면 바뀌지 않는다. MonsterSpawner 가 몬스터 행의 주소를 들고 있으므로 존보다 오래 산다(ZoneApp 이 소유).
class GameData final
{
public:
    // dataDir 의 zones.csv·monsters.csv·spawns.csv.
    [[nodiscard]] static GameData Preload(const std::string& dataDir);

    [[nodiscard]] const ZoneTable& Zones() const noexcept { return _zones; }
    [[nodiscard]] const MonsterTable& Monsters() const noexcept { return _monsters; }

private:
    GameData(ZoneTable zones, MonsterTable monsters) noexcept
        : _zones(std::move(zones))
        , _monsters(std::move(monsters))
    {
    }

    ZoneTable _zones;
    MonsterTable _monsters;
};
