#include "pch.h"
#include "Data/GameData.h"

GameData GameData::Preload(const std::string& dataDir)
{
    const auto path = [&dataDir](const std::string_view file) { return (std::filesystem::path(dataDir) / file).string(); };

    auto zones = ZoneTable::Load(path("zones.csv"));
    auto monsters = MonsterTable::Load(path("monsters.csv"), path("spawns.csv"), zones);
    return GameData(std::move(zones), std::move(monsters));
}
