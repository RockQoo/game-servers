#pragma once

#include "Data/ClassTable.h"
#include "Data/LevelTable.h"
#include "Data/MonsterTable.h"
#include "Data/SkillTable.h"
#include "Data/SpawnTable.h"
#include "Data/ZoneTable.h"

// 데이터 테이블(Data/*.csv) 모음. **전역 하나**라 어디서든 꺼내 쓰고, 꺼낸 행은 **읽기 전용(const)** 이다:
//
//   GetGameData().Get<MonsterSpec>(id)          monsters.csv 한 줄. 없으면 nullptr
//   GetGameData().Get<ZoneDef>(zoneId)          zones.csv 한 줄(좌표 범위까지 계산된 것)
//   GetGameData().Get<ZoneSpawnList>(zoneId)    spawns.csv 를 존마다 모은 것
//   GetGameData().Get<ClassSpec>(class)         classes.csv 한 줄(직업 수치, 기술은 skills.csv 수치로 채워진 것)
//   GetGameData().Get<Common::SkillSpec>(id)    skills.csv 한 줄(기술)
//   GetGameData().Get<LevelSpec>(level)         levels.csv 한 줄(레벨, GetAll 은 1 부터 빈 칸 없이)
//   GetGameData().GetAll<ZoneDef>()             표 전체(span)
//
// 행 타입 하나 = 표 하나다. 행 타입은 `using Key = ...;` 로 찾는 열의 타입을 밝힌다. 없는 표를 Get 하면 컴파일 오류다.
//
// 기동 때 한 번, 서버를 띄우기 전에 GameData::Load(dataDir) 를 부른다. 두 단계다:
//
//   Load     : 표마다 따로 읽는다 -- 형식·범위, 같은 표 안의 겹침(ZoneTable / MonsterTable / SpawnTable / ClassTable / SkillTable /
//              LevelTable::Load)
//   PostLoad : 다 읽은 뒤 -- 표 사이 참조 검사(spawns 의 존·몬스터, classes·monsters 의 기술)와 2차 가공(존 좌표 범위, 존별 스폰 순서,
//              직업·보스 줄에 기술 수치 채우기). 표마다 PostLoad(*this)
//
// 틀리면 파일:줄과 함께 던지고 전역은 바꾸지 않는다 -- 기동 때는 비어 있는 채로, 이미 읽은 표가 있으면 그대로다
// (다 만든 뒤에만 바꾼다, GameDataTest.AFailedLoadKeepsThePreviousData). main 은 로그를 남기고 끝낸다. 조용히 기본값이나 빈 존으로 뜨는 것보다 낫다.
// 표를 늘리면: 표 클래스(Load·필요하면 PostLoad·Find·All), 멤버 하나, Install 의 Load 한 줄, PostLoad 한 줄, Table() 의 분기 한 줄.
// CSV 를 읽는 서버는 모두 이 모양을 따른다.
//
// 읽고 나면 바뀌지 않는다. 서버 스레드가 뜨기 전에 다 읽으므로 잠금 없이 여러 스레드가 읽는다.
// MonsterSpawner 가 몬스터 행의 주소를 들고 있으므로 존보다 오래 산다(프로세스가 끝날 때까지, 테스트만 Unload).
class GameData final
{
public:
    // dataDir 의 zones.csv·monsters.csv·spawns.csv·classes.csv·skills.csv·levels.csv 를 읽어 전역에 둔다. 이미 있으면 바꾼다(테스트).
    // **존이 살아 있는 동안 다시 부르지 않는다** -- 바꾸는 순간 이전 표가 사라져 존(MonsterSpawner)이 든 행 주소가 무효가 된다
    // (Unload 와 같다). 핫 리로드는 하지 않는다: 서버는 기동 때 main 이 한 번만 부른다.
    static void Load(const std::string& dataDir);

    // 레벨이 하나뿐인 levels.csv(레벨 1 이 곧 최대 -- 경험치를 모으지 않는다). 레벨을 보지 않는 테스트의 기본값.
    static constexpr std::string_view kFlatLevelsCsv = "level,exp_to_next,hp_pct,attack_pct\n1,0,100,100\n";

    // 파일 없이 문자열 표로(테스트). 이름은 오류 메시지용 zones.csv·monsters.csv·spawns.csv·classes.csv·skills.csv·levels.csv.
    static void LoadFromText(const std::string_view zonesCsv, const std::string_view monstersCsv, const std::string_view spawnsCsv,
                             const std::string_view classesCsv, const std::string_view skillsCsv,
                             const std::string_view levelsCsv = kFlatLevelsCsv);

    // 전역을 비운다(테스트). 행 주소를 든 존이 남아 있으면 부르지 않는다.
    static void Unload() noexcept;

    [[nodiscard]] static bool IsLoaded() noexcept;

    template <typename TRow>
    [[nodiscard]] const TRow* Get(const typename TRow::Key id) const noexcept
    {
        return Table<TRow>().Find(id);
    }

    template <typename TRow>
    [[nodiscard]] std::span<const TRow> GetAll() const noexcept
    {
        return Table<TRow>().All();
    }

    // 표끼리 주소를 들고 있어(스폰 -> 몬스터 행) 옮기거나 복사하지 않는다.
    GameData(const GameData&) = delete;
    GameData& operator=(const GameData&) = delete;
    GameData(GameData&&) = delete;
    GameData& operator=(GameData&&) = delete;
    ~GameData() = default;

private:
    GameData() = default;

    static void Install(const Core::CsvFile& zones, const Core::CsvFile& monsters, const Core::CsvFile& spawns,
                        const Core::CsvFile& classes, const Core::CsvFile& skills, const Core::CsvFile& levels);
    void PostLoad();

    // 행 타입 -> 그 행을 가진 표.
    template <typename TRow>
    [[nodiscard]] const auto& Table() const noexcept
    {
        if constexpr (std::is_same_v<TRow, ZoneDef>)
        {
            return _zones;
        }
        else if constexpr (std::is_same_v<TRow, MonsterSpec>)
        {
            return _monsters;
        }
        else if constexpr (std::is_same_v<TRow, ZoneSpawnList>)
        {
            return _spawns;
        }
        else if constexpr (std::is_same_v<TRow, ClassSpec>)
        {
            return _classes;
        }
        else if constexpr (std::is_same_v<TRow, Common::SkillSpec>)
        {
            return _skills;
        }
        else if constexpr (std::is_same_v<TRow, LevelSpec>)
        {
            return _levels;
        }
        else
        {
            static_assert(sizeof(TRow) == 0, "GameData 에 없는 표다(Table() 에 분기를 더한다)");
        }
    }

    ZoneTable _zones;
    MonsterTable _monsters;
    SpawnTable _spawns;
    ClassTable _classes;
    SkillTable _skills;
    LevelTable _levels;
};

// 전역 GameData. GameData::Load 전에 부르면 던진다(그래서 참조).
[[nodiscard]] const GameData& GetGameData();
