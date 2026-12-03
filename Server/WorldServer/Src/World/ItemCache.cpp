#include "pch.h"
#include "World/ItemCache.h"

#include "Server/Core/Src/Packet/ByteReader.h"

namespace
{
    // 개수 변경 태스크의 본문: itemId, 종류(클라이언트 표시용), 새 개수, 이전 개수.
    struct ItemCountPayload
    {
        Common::ItemId itemId{};
        EItemType itemType{};
        int32_t newCount{};
        int32_t prevCount{};
    };

    [[nodiscard]] std::optional<ItemCountPayload> ReadCount(const std::span<const byte> taskPayload)
    {
        Core::ByteReader reader(taskPayload);
        ItemCountPayload payload;
        reader >> payload.itemId >> payload.itemType >> payload.newCount >> payload.prevCount;
        if (!reader.IsValid())
        {
            return std::nullopt;
        }
        return payload;
    }
}

bool ItemCache::LoadFrom(const Core::DbResultSet& rows)
{
    _items.clear();
    for (const auto& row : rows)
    {
        const auto itemIdValue = Core::GetInt64(row, 0);
        const auto itemType = Core::GetInt64(row, 1);
        const auto count = Core::GetInt64(row, 2);
        if (!itemIdValue || !itemType || !count)
        {
            LOG.Error(ELogCategory::Db, "아이템 적재 컬럼 형태가 예상과 다르다");
            return false;
        }

        const Common::ItemId itemId{*itemIdValue};
        _items.emplace(itemId, Common::ItemInfo{itemId, static_cast<EItemType>(*itemType), static_cast<int32_t>(*count)});
    }

    return true;
}

bool ItemCache::Verify(const Common::EItemTask subTask, const std::span<const byte> taskPayload) const
{
    switch (subTask)
    {
    case Common::EItemTask::Added:
        {
            Core::ByteReader reader(taskPayload);
            Common::ItemInfo info;
            reader >> info;
            return reader.IsValid() && info.IsValid() && !_items.contains(info.itemId);
        }

    case Common::EItemTask::CountChanged:
        {
            const auto payload = ReadCount(taskPayload);
            if (!payload)
            {
                return false;
            }
            const auto it = _items.find(payload->itemId);
            return it != _items.end() && it->second.count == payload->prevCount;
        }

    default:
        return false;
    }
}

void ItemCache::Apply(const Common::EItemTask subTask, const std::span<const byte> taskPayload,
                      const Common::PlayerId playerId, std::vector<Core::DbCommand>& commands)
{
    switch (subTask)
    {
    case Common::EItemTask::Added:
        {
            Core::ByteReader reader(taskPayload);
            Common::ItemInfo info;
            reader >> info;
            if (!reader.IsValid())
            {
                return;
            }

            // itemId 는 존이 이미 확정한 RUID 다 -- 클라이언트는 벌써 이 id 로 묶음을 들고 있다.
            commands.push_back(Core::DbCommand{"dbo.usp_items_upsert",
                {info.itemId.Value(), playerId.Value(), static_cast<int64_t>(info.itemType), static_cast<int64_t>(info.count)}});
            _items.insert_or_assign(info.itemId, info);
        }
        break;

    case Common::EItemTask::CountChanged:
        {
            const auto payload = ReadCount(taskPayload);
            if (!payload)
            {
                return;
            }
            const auto it = _items.find(payload->itemId);
            if (it == _items.end())
            {
                return;   // Verify 를 통과했으면 없을 수 없다
            }

            it->second.count = payload->newCount;
            commands.push_back(Core::DbCommand{"dbo.usp_items_upsert",
                {payload->itemId.Value(), playerId.Value(), static_cast<int64_t>(it->second.itemType), static_cast<int64_t>(payload->newCount)}});
        }
        break;

    default:
        LOG.Warning(ELogCategory::Db, "알 수 없는 Item 세부 태스크")
            .KV("PlayerId", playerId).KV("SubTask", static_cast<uint32_t>(subTask));
        break;
    }
}

void ItemCache::OutEnterZone(Common::W2ZEnterZone& packet) const
{
    packet.items.clear();
    packet.items.reserve(_items.size());
    for (const auto& [itemId, info] : _items)
    {
        packet.items.push_back(info);
    }
    // 가방 칸 순서를 지키려고 id(= 만든 순서) 순으로 싣는다.
    std::ranges::sort(packet.items, std::ranges::less{}, &Common::ItemInfo::itemId);
}

const Common::ItemInfo* ItemCache::Find(const Common::ItemId itemId) const
{
    const auto it = _items.find(itemId);
    return it == _items.end() ? nullptr : &it->second;
}
