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
            Core::CsvFile::Load(path("spawns.csv")), Core::CsvFile::Load(path("classes.csv")));
}

void GameData::LoadFromText(const std::string_view zonesCsv, const std::string_view monstersCsv, const std::string_view spawnsCsv,
                            const std::string_view classesCsv)
{
    Install(Core::CsvFile::Parse(zonesCsv, "zones.csv"), Core::CsvFile::Parse(monstersCsv, "monsters.csv"),
            Core::CsvFile::Parse(spawnsCsv, "spawns.csv"), Core::CsvFile::Parse(classesCsv, "classes.csv"));
}

void GameData::Install(const Core::CsvFile& zones, const Core::CsvFile& monsters, const Core::CsvFile& spawns,
                       const Core::CsvFile& classes)
{
    // 다 만든 뒤에만 전역에 둔다 -- 중간에 던지면 전역은 그대로다.
    std::unique_ptr<GameData> data(new GameData());
    data->_zones.Load(zones);
    data->_monsters.Load(monsters);
    data->_spawns.Load(spawns);
    data->_classes.Load(classes);
    data->PostLoad();
    s_instance = std::move(data);
}

void GameData::PostLoad()
{
    // 순서: 다른 표가 기대는 표부터(스폰은 존 목록과 몬스터 행을 본다).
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
