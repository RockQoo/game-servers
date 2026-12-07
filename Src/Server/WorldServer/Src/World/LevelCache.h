#pragma once

#include "Server/Core/Src/Db/DbCommand.h"

#include "Server/Common/Src/Ids.h"
#include "Server/Common/Src/LevelInfo.h"
#include "Server/Common/Src/TaskKind.h"
#include "Server/Common/Src/Packet/WorldPackets.h"

// World 가 들고 있는 그 사람의 레벨·경험치 **거울**(Docs/levels.html). 규약은 CurrencyCache 와 같다 -- 판정하지 않고(World 는
// levels.csv 를 읽지 않는다), 존이 정한 결과를 반영해 다음 존과 로그인 결과에 넘겨줄 뿐이다.
class LevelCache final
{
public:
    // usp_players_load ④ 집합(플레이어 행 하나: class_id, level, exp)의 1·2번 열. 직업(0번 열)은 PlayerInfo 가 읽는다.
    // 행이 없거나 범위 밖(level 1~255, exp 0 이상)이면 false -- DB CHECK 가 막으므로 걸리면 SP·스키마가 이 빌드와 어긋난 것이다.
    [[nodiscard]] bool LoadFrom(const Core::DbResultSet& rows);

    // 태스크(LevelUpdate, 본문 = LevelInfo New + Prev)의 Prev(이전 레벨·경험치)가 이 캐시와 같은지 본다. 규약은 CurrencyCache::Verify 와 같다.
    [[nodiscard]] Common::ETaskVerifyResult Verify(const Common::TaskRecord& task) const;

    // Verify 가 Mismatch 로 거절한 태스크의 New·Prev 와 이 캐시의 같은 자리 값(로그용, PlayerInfo::VerifyUnitOfWork 의 Error 한 줄).
    // 본문을 못 읽으면 Common::TaskVerifyValues::Unreadable().
    [[nodiscard]] Common::TaskVerifyValues DescribeForLog(const Common::TaskRecord& task) const;

    // 새 값으로 덮고 usp_players_level_update 를 commands 에 적는다(세부 태스크는 Updated 하나뿐이다).
    void Apply(const Common::TaskRecord& task, const Common::PlayerId playerId, std::vector<Core::DbCommand>& commands);

    void OutEnterZone(Common::W2ZEnterZone& packet) const { packet.level = _level; }

    [[nodiscard]] const Common::LevelInfo& Get() const noexcept { return _level; }

private:
    Common::LevelInfo _level{Common::kStartLevel};
};
