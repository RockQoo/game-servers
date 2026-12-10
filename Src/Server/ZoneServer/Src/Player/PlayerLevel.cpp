#include "pch.h"
#include "Player/PlayerLevel.h"

#include "Data/GameData.h"
#include "Player/LevelModel.h"
#include "Player/Player.h"
#include "Server/Common/Src/TaskKind.h"
#include "Task/ZoneUnitOfWork.h"
#include "Zone/Zone.h"

#include "Server/Common/Src/Packet/ZoneLinkPackets.h"
#include "Server/Common/Src/Packet/ZonePackets.h"

void PlayerLevel::Init(Player& player, Common::W2ZEnterZone& packet)
{
    AddModel(player, packet.level, GetGameData().GetAll<LevelSpec>());
}

void PlayerLevel::AddModel(Player& player, const Common::LevelInfo start, const std::span<const LevelSpec> table)
{
    player.AddModel<LevelModel>(start, table);
    (void)ApplyLevelStats(player, true);
}

CombatComponent::ResourceView PlayerLevel::ApplyLevelStats(Player& player, const bool healToFull)
{
    const auto& level = player.Get<LevelModel>();
    const auto maxHp = level.Spec().ScaleHp(player.GetClassSpec().maxHp);
    const auto maxMp = level.Spec().ScaleMp(player.GetClassSpec().maxMp);
    return player.Get<CombatComponent>().WLock()->ApplyLevel(level.Get().level, maxHp, maxMp, healToFull);
}

void PlayerLevel::GrantKillExp(Player& player, Zone& zone, const int32_t exp)
{
    auto& level = player.Get<LevelModel>();
    if (exp <= 0 || level.IsMaxLevel())
    {
        return;   // 작업 단위를 열지 않는다(열 때마다 RUID 하나를 태운다)
    }

    const auto before = level.Get();

    std::optional<CombatComponent::ResourceView> leveledUp;
    {
        ZoneUnitOfWork unitOfWork(&player);
        if (unitOfWork.IsFrozen())
        {
            return;
        }

        const auto gained = level.AddExp(exp, unitOfWork);
        if (!gained)
        {
            unitOfWork.SetError(gained.error());
            return;
        }
        if (*gained > 0)
        {
            leveledUp = ApplyLevelStats(player, true);   // 같은 작업 단위 안: 되돌리면 Rollback 이 이것도 되돌린다
        }
    }   // 통지는 커밋 뒤

    if (!leveledUp)
    {
        return;
    }

    const auto after = level.Get();
    zone.NotifyVisible(player.GetUnitId(), Common::Z2CLevelUpNotify{
        .unitId = player.GetUnitId(),
        .level = after.level,
        .hp = leveledUp->hp.hp,
        .maxHp = leveledUp->hp.maxHp,
    });
    CombatComponent::SendMp(zone, player, leveledUp->mp);
    LOG.Info(ELogCategory::Zone, "레벨 업")
        .KV("Zone", zone.GetZoneId()).KV("PlayerId", player.GetPlayerId())
        .KV("From", before.level).KV("To", after.level).KV("Exp", after.exp).KV("MaxHp", leveledUp->hp.maxHp).KV("MaxMp", leveledUp->mp.maxMp);
}

void PlayerLevel::Rollback(Player& player, const Core::ITask& task, Core::RollbackUnitOfWork& sink)
{
    if (static_cast<Common::ETaskType>(task.Kind()) != Common::ETaskType::LevelUpdate)
    {
        LOG.Error(ELogCategory::Zone, "되돌릴 줄 모르는 태스크 -- 메모리와 DB가 어긋난다")
            .KV("TaskKind", task.Kind());
        return;
    }

    // 레벨 업으로 가득 채운 HP 는 되돌리지 않고 최대를 넘는 만큼만 자른다(이전 HP 를 들고 있지 않다).
    player.Get<LevelModel>().SetLevel(static_cast<const Common::LevelUpdateTask&>(task).Value().Prev(), sink);
    (void)ApplyLevelStats(player, false);
}

void PlayerLevel::OutSnapshot(const Player& player, Common::Z2CPlayerSnapshot& snapshot)
{
    snapshot.level = player.Get<LevelModel>().Get();
}
