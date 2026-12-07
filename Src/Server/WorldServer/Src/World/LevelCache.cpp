#include "pch.h"
#include "World/LevelCache.h"

bool LevelCache::LoadFrom(const Core::DbResultSet& rows)
{
    const auto level = rows.empty() ? std::nullopt : Core::GetInt64(rows.front(), 1);
    const auto exp = rows.empty() ? std::nullopt : Core::GetInt64(rows.front(), 2);
    if (!level || !exp || *level < 1 || *level > 255 || *exp < 0 || *exp > std::numeric_limits<int32_t>::max())
    {
        LOG.Error(ELogCategory::Db, "레벨 적재 실패 -- usp_players_load ④ 집합에 level·exp 가 없거나 범위 밖")
            .KV("Rows", rows.size()).KV("Level", level.value_or(-1)).KV("Exp", exp.value_or(-1));
        return false;
    }

    _level = Common::LevelInfo{.level = static_cast<uint8_t>(*level), .exp = static_cast<int32_t>(*exp)};
    return true;
}

Common::ETaskVerifyResult LevelCache::Verify(const Common::TaskRecord& task) const
{
    const auto level = Common::ReadTask<Common::LevelUpdateTask>(task);
    if (!level)
    {
        return Common::ToVerifyResult(level.error());
    }

    return level->Prev() == _level ? Common::ETaskVerifyResult::Ok : Common::ETaskVerifyResult::Mismatch;
}

Common::TaskVerifyValues LevelCache::DescribeForLog(const Common::TaskRecord& task) const
{
    const auto level = Common::ReadTask<Common::LevelUpdateTask>(task);
    if (!level)
    {
        return Common::TaskVerifyValues::Unreadable();
    }

    const auto describe = [](const Common::LevelInfo& info) { return std::format("level={} exp={}", info.level, info.exp); };
    return {describe(level->New()), describe(level->Prev()), describe(_level)};
}

void LevelCache::Apply(const Common::TaskRecord& task, const Common::PlayerId playerId, std::vector<Core::DbCommand>& commands)
{
    const auto level = Common::ReadTask<Common::LevelUpdateTask>(task);
    if (!level)
    {
        return;
    }

    const auto& next = level->New();
    const auto& prev = level->Prev();
    _level = next;
    commands.push_back(Core::DbCommand{"dbo.usp_players_level_update",
        {playerId.Value(), next.level, static_cast<int64_t>(next.exp)}});

    LOG.Debug(ELogCategory::Db, "Level 태스크 반영")
        .KV("PlayerId", playerId)
        .KV("PrevLevel", prev.level).KV("PrevExp", prev.exp)
        .KV("Level", next.level).KV("Exp", next.exp);
}
