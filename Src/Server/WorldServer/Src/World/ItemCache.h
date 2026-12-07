#pragma once

#include "Server/Core/Src/Db/DbCommand.h"

#include "Server/Common/Src/Ids.h"
#include "Server/Common/Src/ItemInfo.h"
#include "Server/Common/Src/TaskKind.h"
#include "Server/Common/Src/Packet/WorldPackets.h"

// World 가 들고 있는 그 사람의 가방 **거울**. 규약은 MailCache 와 같다 -- 판정하지 않고(칸·묶음 상한은 존의
// BagModel 이 이미 봤다), 존이 정한 결과를 반영해 다음 존에 넘겨줄 뿐이다.
//
// **스레드 규약**: PlayerInfo 의 ③(그 사람 레인 전용)이라 락이 없다.
class ItemCache final
{
public:
    [[nodiscard]] bool LoadFrom(const Core::DbResultSet& rows);

    // 태스크(ItemAdd·ItemCount, 본문 = ItemInfo New + Prev)의 Prev 가 이 캐시와 맞는지 본다. 새 묶음은 Prev 가 빈 값("그 itemId 가
    // 없었다"), 개수 변경은 Prev 가 캐시의 그 묶음과 같은 개수·종류다(New 와 같은 묶음이어야 한다). 반영하지 않는다(PlayerInfo::VerifyUnitOfWork 의 두 패스).
    [[nodiscard]] Common::ETaskVerifyResult Verify(const Common::TaskRecord& task) const;

    // Verify 가 Mismatch 로 거절한 태스크의 New·Prev 와 이 캐시의 같은 자리 값(로그용, PlayerInfo::VerifyUnitOfWork 의 Error 한 줄).
    // 본문을 못 읽으면 Common::TaskVerifyValues::Unreadable().
    [[nodiscard]] Common::TaskVerifyValues DescribeForLog(const Common::TaskRecord& task) const;

    void Apply(const Common::TaskRecord& task, const Common::PlayerId playerId, std::vector<Core::DbCommand>& commands);

    void OutEnterZone(Common::W2ZEnterZone& packet) const;

    [[nodiscard]] size_t Count() const noexcept { return _items.size(); }

    // 테스트가 본다. 없으면 nullptr.
    [[nodiscard]] const Common::ItemInfo* Find(const Common::ItemId itemId) const;

private:
    std::unordered_map<Common::ItemId, Common::ItemInfo> _items;
};
