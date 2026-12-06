#include "pch.h"
#include "World/LevelCache.h"

#include "Server/Core/Src/Packet/ByteReader.h"

namespace
{
    // 태스크 본문: 새 LevelInfo(5바이트) + 이전 LevelInfo(5바이트). 존 ZoneUnitOfWork::MakeTaskRecords 와 같은 순서.
    struct LevelPayload
    {
        Common::LevelInfo next;
        Common::LevelInfo prev;
    };

    [[nodiscard]] std::optional<LevelPayload> ReadPayload(const std::span<const byte> taskPayload)
    {
        Core::ByteReader reader(taskPayload);
        LevelPayload payload;
        reader >> payload.next >> payload.prev;
        if (!reader.IsValid())
        {
            return std::nullopt;
        }
        return payload;
    }
}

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

bool LevelCache::Verify(const std::span<const byte> taskPayload) const
{
    const auto payload = ReadPayload(taskPayload);
    return payload && payload->prev == _level;
}

void LevelCache::Apply(const std::span<const byte> taskPayload, const Common::PlayerId playerId,
                       std::vector<Core::DbCommand>& commands)
{
    const auto payload = ReadPayload(taskPayload);
    if (!payload)
    {
        return;
    }

    _level = payload->next;
    commands.push_back(Core::DbCommand{"dbo.usp_players_level_update",
        {playerId.Value(), payload->next.level, static_cast<int64_t>(payload->next.exp)}});

    LOG.Debug(ELogCategory::Db, "Level 태스크 반영")
        .KV("PlayerId", playerId)
        .KV("PrevLevel", payload->prev.level).KV("PrevExp", payload->prev.exp)
        .KV("Level", payload->next.level).KV("Exp", payload->next.exp);
}
