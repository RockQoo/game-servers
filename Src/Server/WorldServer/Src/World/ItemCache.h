#pragma once

#include "Server/Core/Src/Db/DbCommand.h"

#include "Server/Common/Src/Ids.h"
#include "Server/Common/Src/ItemInfo.h"
#include "Server/Common/Src/TaskKind.h"
#include "Server/Common/Src/Packet/ZoneLinkPackets.h"

// 판정하지 않는 거울(MailCache 와 같은 규약, 칸·묶음 상한은 존의 BagModel 이 봤다). PlayerInfo ③이라 잠금이 없다.
class ItemCache final
{
public:
    [[nodiscard]] bool TryLoadFrom(const Core::DbResultSet& rows);

    // 반영하지 않는다(MailCache::Verify 와 같은 두 패스).
    [[nodiscard]] Common::ETaskVerifyResult Verify(const Common::TaskRecord& task) const;

    [[nodiscard]] Common::TaskVerifyValues DescribeForLog(const Common::TaskRecord& task) const;

    void Apply(const Common::TaskRecord& task, const Common::PlayerId playerId, std::vector<Core::DbCommand>& commands);

    void OutEnterZone(Common::W2ZEnterZone& packet) const;

    [[nodiscard]] size_t Count() const noexcept { return _items.size(); }

    // 테스트용.
    [[nodiscard]] const Common::ItemInfo* Find(const Common::ItemId itemId) const;

private:
    std::unordered_map<Common::ItemId, Common::ItemInfo> _items;
};
