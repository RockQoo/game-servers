#pragma once

#include "Server/Core/Src/Db/DbCommand.h"

#include "Server/Common/Src/CurrencyType.h"
#include "Server/Common/Src/Ids.h"
#include "Server/Common/Src/TaskKind.h"
#include "Server/Common/Src/Packet/WorldPackets.h"

// World 가 들고 있는 그 사람의 지갑 **거울**. 규약은 MailCache 와 같다 -- 판정하지 않고,
// 존이 정한 결과를 반영해 다음 존에 넘겨줄 뿐이다.
class CurrencyCache final
{
public:
    [[nodiscard]] bool LoadFrom(const Core::DbResultSet& rows);

    // 태스크(CurrencyUpdate, 본문 = CurrencyInfo New + Prev)의 Prev(이전 잔액)가 이 캐시와 같은지 본다. New·Prev 의 종류가 다르면
    // 어긋난 것이다. 규약은 MailCache::Verify 와 같다.
    [[nodiscard]] Common::ETaskVerifyResult Verify(const Common::TaskRecord& task) const;

    // Verify 가 Mismatch 로 거절한 태스크의 New·Prev 와 이 캐시의 같은 자리 값(로그용, PlayerInfo::VerifyUnitOfWork 의 Error 한 줄).
    // 본문을 못 읽으면 Common::TaskVerifyValues::Unreadable().
    [[nodiscard]] Common::TaskVerifyValues DescribeForLog(const Common::TaskRecord& task) const;

    // **세부 태스크가 없다** -- 재화 변경은 "새 값으로 덮는다" 하나뿐이다.
    void Apply(const Common::TaskRecord& task, const Common::PlayerId playerId, std::vector<Core::DbCommand>& commands);

    void OutEnterZone(Common::W2ZEnterZone& packet) const;

    [[nodiscard]] size_t Count() const noexcept { return _currencies.size(); }

private:
    std::unordered_map<Common::ECurrencyType, int64_t> _currencies;
};
