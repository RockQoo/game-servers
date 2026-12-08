#pragma once

#include "Server/Core/Src/Db/DbCommand.h"

#include "Server/Common/Src/CurrencyType.h"
#include "Server/Common/Src/Ids.h"
#include "Server/Common/Src/TaskKind.h"
#include "Server/Common/Src/Packet/WorldPackets.h"

// 판정하지 않는 거울(MailCache 와 같은 규약).
class CurrencyCache final
{
public:
    [[nodiscard]] bool LoadFrom(const Core::DbResultSet& rows);

    // New·Prev 의 종류가 다르면 어긋난 것이다. 규약은 MailCache::Verify 와 같다.
    [[nodiscard]] Common::ETaskVerifyResult Verify(const Common::TaskRecord& task) const;

    [[nodiscard]] Common::TaskVerifyValues DescribeForLog(const Common::TaskRecord& task) const;

    // 세부 태스크가 없다: 재화 변경은 새 값으로 덮기 하나뿐이다.
    void Apply(const Common::TaskRecord& task, const Common::PlayerId playerId, std::vector<Core::DbCommand>& commands);

    void OutEnterZone(Common::W2ZEnterZone& packet) const;

    [[nodiscard]] size_t Count() const noexcept { return _currencies.size(); }

private:
    std::unordered_map<Common::ECurrencyType, int64_t> _currencies;
};
