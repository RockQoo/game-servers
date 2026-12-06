#include "pch.h"
#include "Player/PlayerLevel.h"

#include "Player/Player.h"
#include "Task/ZoneUnitOfWork.h"
#include "Zone/Zone.h"

#include "Server/Common/Src/Packet/ZonePackets.h"

void PlayerLevel::GrantKillExp(Player& player, Zone& zone, const int32_t exp)
{
    if (exp <= 0 || player.GetLevel().IsMaxLevel())
    {
        return;   // 줄 것이 없다(작업 단위를 열지 않는다 -- 열 때마다 RUID 하나를 태운다)
    }

    const auto before = player.GetLevel().Get();
    std::optional<CombatComponent::HpView> leveledUp;   // 레벨이 올랐으면 오른 뒤 HP
    {
        ZoneUnitOfWork unitOfWork(&player);   // 요청 없이 서버가 연 작업(요청 번호 0) -- 클라이언트는 Z2CTaskResult{0} 로 받는다
        if (unitOfWork.IsFrozen())
        {
            return;   // 존을 옮기는 중이다(줍기·즉시 지급과 같은 규칙)
        }

        const auto gained = player.GetLevel().AddExp(exp, unitOfWork);
        if (!gained)
        {
            unitOfWork.SetError(gained.error());
            return;
        }
        if (*gained > 0)
        {
            leveledUp = player.ApplyLevelStats(true);   // 같은 작업 단위 안 -- 되돌리면 RollbackUoW 가 이것도 되돌린다
        }
    }   // 커밋(소멸자): World(캐시 Verify -> DB usp_players_level_update), 그 클라이언트에 LevelUpdate 태스크

    if (!leveledUp)
    {
        return;
    }

    const auto after = player.GetLevel().Get();
    zone.NotifyVisible(player.GetUnitId(), Common::Z2CLevelUpNotify{
        .unitId = player.GetUnitId(),
        .level = after.level,
        .hp = leveledUp->hp,
        .maxHp = leveledUp->maxHp,
    });
    LOG.Info(ELogCategory::Zone, "레벨 업")
        .KV("Zone", zone.GetZoneId()).KV("PlayerId", player.GetPlayerId())
        .KV("From", before.level).KV("To", after.level).KV("Exp", after.exp).KV("MaxHp", leveledUp->maxHp);
}
