#pragma once

#include "Server/Core/Src/Db/DbCommand.h"

#include "Server/Common/Src/Ids.h"
#include "Server/Common/Src/LevelInfo.h"
#include "Server/Common/Src/TaskKind.h"
#include "Server/Common/Src/Packet/ZoneLinkPackets.h"

// 판정하지 않는 거울(MailCache 와 같은 규약, World 는 levels.csv 를 읽지 않는다). 자세히: Docs/levels.html
class LevelCache final
{
public:
    // usp_players_load ④ 집합의 1·2번 열(0번 직업은 PlayerInfo 가 읽는다). 범위 밖이면 false: DB CHECK 가 막으므로
    // 걸리면 SP·스키마가 이 빌드와 어긋난 것이다.
    [[nodiscard]] bool TryLoadFrom(const Core::DbResultSet& rows);

    [[nodiscard]] Common::ETaskVerifyResult Verify(const Common::TaskRecord& task) const;

    [[nodiscard]] Common::TaskVerifyValues DescribeForLog(const Common::TaskRecord& task) const;

    void Apply(const Common::TaskRecord& task, const Common::PlayerId playerId, std::vector<Core::DbCommand>& commands);

    void OutEnterZone(Common::W2ZEnterZone& packet) const { packet.level = _level; }

    [[nodiscard]] const Common::LevelInfo& Get() const noexcept { return _level; }

private:
    Common::LevelInfo _level{Common::kStartLevel};
};
