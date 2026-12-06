#include "pch.h"
#include "Data/GameData.h"

#include "Server/Core/Src/Base/CoreException.h"
#include "Server/Core/Src/Base/CsvFile.h"

namespace
{
    std::unique_ptr<const GameData> s_instance;
}

void GameData::Load(const std::string& dataDir)
{
    const auto path = [&dataDir](const std::string_view file) { return (std::filesystem::path(dataDir) / file).string(); };
    Install(Core::CsvFile::Load(path("zones.csv")), Core::CsvFile::Load(path("monsters.csv")),
            Core::CsvFile::Load(path("spawns.csv")), Core::CsvFile::Load(path("classes.csv")), Core::CsvFile::Load(path("skills.csv")),
            Core::CsvFile::Load(path("levels.csv")));
}

void GameData::LoadFromText(const std::string_view zonesCsv, const std::string_view monstersCsv, const std::string_view spawnsCsv,
                            const std::string_view classesCsv, const std::string_view skillsCsv, const std::string_view levelsCsv)
{
    Install(Core::CsvFile::Parse(zonesCsv, "zones.csv"), Core::CsvFile::Parse(monstersCsv, "monsters.csv"),
            Core::CsvFile::Parse(spawnsCsv, "spawns.csv"), Core::CsvFile::Parse(classesCsv, "classes.csv"),
            Core::CsvFile::Parse(skillsCsv, "skills.csv"), Core::CsvFile::Parse(levelsCsv, "levels.csv"));
}

void GameData::Install(const Core::CsvFile& zones, const Core::CsvFile& monsters, const Core::CsvFile& spawns,
                       const Core::CsvFile& classes, const Core::CsvFile& skills, const Core::CsvFile& levels)
{
    // 다 만든 뒤에만 전역에 둔다 -- 중간에 던지면 전역은 그대로다.
    std::unique_ptr<GameData> data(new GameData());
    data->_zones.Load(zones);
    data->_monsters.Load(monsters);
    data->_spawns.Load(spawns);
    data->_classes.Load(classes);
    data->_skills.Load(skills);
    data->_levels.Load(levels);
    data->PostLoad();
    s_instance = std::move(data);
}

void GameData::PostLoad()
{
    // 순서: 다른 표가 기대는 표부터(직업·몬스터는 기술 줄을, 스폰은 존 목록과 몬스터 행을 본다). 기술·레벨 표는 PostLoad 가 없다.
    _classes.PostLoad(*this);
    _monsters.PostLoad(*this);
    _zones.PostLoad(*this);
    _spawns.PostLoad(*this);
}

void GameData::Unload() noexcept
{
    s_instance.reset();
}

bool GameData::IsLoaded() noexcept
{
    return s_instance != nullptr;
}

const GameData& GetGameData()
{
    if (!s_instance)
    {
        throw Core::CoreException(Core::ECoreErrorCode::InvalidArgument, "GameData::Load 전에 GetGameData 를 불렀다");
    }
    return *s_instance;
}
