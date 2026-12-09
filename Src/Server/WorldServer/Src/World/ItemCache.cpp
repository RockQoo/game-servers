#include "pch.h"
#include "World/ItemCache.h"

namespace
{
    [[nodiscard]] int64_t NowUt()
    {
        return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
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
        _items.emplace(itemId, Common::ItemInfo{itemId, static_cast<Common::ItemTemplateId>(*itemType), static_cast<int32_t>(*count)});
    }

    return true;
}

Common::ETaskVerifyResult ItemCache::Verify(const Common::TaskRecord& task) const
{
    switch (static_cast<Common::ETaskType>(task.kind))
    {
    case Common::ETaskType::ItemAdd:
        {
            // Prev 는 빈 값이라 New 의 itemId 가 캐시에 이미 있으면 어긋난 것이다.
            const auto item = Common::ReadTask<Common::ItemAddTask>(task);
            if (!item)
            {
                return Common::ToVerifyResult(item.error());
            }

            return item->New().IsValid() && !item->Prev().IsValid() && !_items.contains(item->New().itemId)
                ? Common::ETaskVerifyResult::Ok : Common::ETaskVerifyResult::Mismatch;
        }

    case Common::ETaskType::ItemCount:
        {
            const auto item = Common::ReadTask<Common::ItemCountTask>(task);
            if (!item)
            {
                return Common::ToVerifyResult(item.error());
            }

            if (item->New().itemId != item->Prev().itemId || item->New().templateId != item->Prev().templateId)
            {
                return Common::ETaskVerifyResult::Mismatch;
            }

            const auto it = _items.find(item->Prev().itemId);
            return it != _items.end() && it->second.templateId == item->Prev().templateId && it->second.count == item->Prev().count
                ? Common::ETaskVerifyResult::Ok : Common::ETaskVerifyResult::Mismatch;
        }

    case Common::ETaskType::ItemDel:
        {
            // New 는 빈 값, Prev 는 지운 묶음 전체라 캐시의 그 묶음과 종류·개수까지 같아야 한다.
            const auto item = Common::ReadTask<Common::ItemDelTask>(task);
            if (!item)
            {
                return Common::ToVerifyResult(item.error());
            }
            if (item->New().IsValid() || !item->Prev().IsValid())
            {
                return Common::ETaskVerifyResult::Mismatch;
            }

            const auto it = _items.find(item->Prev().itemId);
            return it != _items.end() && it->second.templateId == item->Prev().templateId && it->second.count == item->Prev().count
                ? Common::ETaskVerifyResult::Ok : Common::ETaskVerifyResult::Mismatch;
        }

    default:
        return Common::ETaskVerifyResult::UnknownKind;
    }
}

Common::TaskVerifyValues ItemCache::DescribeForLog(const Common::TaskRecord& task) const
{
    const auto describe = [](const Common::ItemInfo& info) {
        return info.IsValid() ? std::format("itemId={} template={} count={}", info.itemId.Value(), info.templateId, info.count)
                              : std::string("없음");
    };
    const auto describeCached = [&](const Common::ItemId itemId) {
        const auto it = _items.find(itemId);
        return it != _items.end() ? describe(it->second) : std::format("itemId={} 없음", itemId.Value());
    };

    // Verify 와 같은 자리를 본다.
    switch (static_cast<Common::ETaskType>(task.kind))
    {
    case Common::ETaskType::ItemAdd:
        if (const auto item = Common::ReadTask<Common::ItemAddTask>(task))
        {
            return {describe(item->New()), describe(item->Prev()), describeCached(item->New().itemId)};
        }
        break;

    case Common::ETaskType::ItemCount:
        if (const auto item = Common::ReadTask<Common::ItemCountTask>(task))
        {
            return {describe(item->New()), describe(item->Prev()), describeCached(item->Prev().itemId)};
        }
        break;

    case Common::ETaskType::ItemDel:
        if (const auto item = Common::ReadTask<Common::ItemDelTask>(task))
        {
            return {describe(item->New()), describe(item->Prev()), describeCached(item->Prev().itemId)};
        }
        break;

    default:
        break;
    }

    return Common::TaskVerifyValues::Unreadable();
}

void ItemCache::Apply(const Common::TaskRecord& task, const Common::PlayerId playerId, std::vector<Core::DbCommand>& commands)
{
    switch (static_cast<Common::ETaskType>(task.kind))
    {
    case Common::ETaskType::ItemAdd:
        if (const auto item = Common::ReadTask<Common::ItemAddTask>(task))
        {
            // itemId 는 존이 확정한 RUID 다(클라이언트가 벌써 이 id 로 들고 있다).
            const auto& info = item->New();
            commands.push_back(Core::DbCommand{"dbo.usp_items_upsert",
                {info.itemId.Value(), playerId.Value(), static_cast<int64_t>(info.templateId), static_cast<int64_t>(info.count)}});
            _items.insert_or_assign(info.itemId, info);
        }
        break;

    case Common::ETaskType::ItemCount:
        if (const auto item = Common::ReadTask<Common::ItemCountTask>(task))
        {
            const auto& next = item->New();
            const auto it = _items.find(next.itemId);
            if (it == _items.end())
            {
                return;   // Verify 를 통과했으면 없을 수 없다
            }

            it->second.count = next.count;
            commands.push_back(Core::DbCommand{"dbo.usp_items_upsert",
                {next.itemId.Value(), playerId.Value(), static_cast<int64_t>(it->second.templateId), static_cast<int64_t>(next.count)}});
        }
        break;

    case Common::ETaskType::ItemDel:
        if (const auto item = Common::ReadTask<Common::ItemDelTask>(task))
        {
            const auto itemId = item->Prev().itemId;
            _items.erase(itemId);
            // 행을 지우지 않고 삭제 시각만 남긴다(items.sql 규칙 5).
            commands.push_back(Core::DbCommand{"dbo.usp_items_delete", {itemId.Value(), playerId.Value(), NowUt()}});
        }
        break;

    default:
        LOG.Warning(ELogCategory::Db, "알 수 없는 Item 태스크")
            .KV("PlayerId", playerId).KV("TaskKind", task.kind);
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
