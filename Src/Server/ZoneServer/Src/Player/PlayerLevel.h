#pragma once

#include "Player/LevelSpec.h"
#include "Player/PlayerContents.h"
#include "Unit/CombatComponent.h"

#include "Server/Common/Src/LevelInfo.h"

class Zone;

// 경험치는 처치로만 준다(Docs/levels.html): TICK 이 EZoneMsg::KillLoot 로 처치자 BASIC 에 넘기고, 처치한 그 객체인지 본
// 뒤(ZoneProcessor::OnKillLoot) 부른다.
class PlayerLevel final
{
public:
    PlayerLevel() = delete;

    static void Init(Player& player, Common::W2ZEnterZone& packet);

    // 전제: TryAddUnit 전에만. 전역 표 없이 세우는 테스트도 부른다(Tests/TestPlayer.h).
    static void AddModel(Player& player, const Common::LevelInfo start, const std::span<const LevelSpec> levelSpecs);

    // 전제: 그 사람 BASIC 레인. 전투 칸도 같은 작업 단위 안에서 바꿔 되돌리면 Rollback 이 둘 다 되돌리고, 통지는 커밋 뒤에만 보낸다.
    // 존 이동 중이면 그 경험치는 사라진다. 쓰러져 있어도 준다: 룻과 달리 남길 곳이 없다.
    static void GrantKillExp(Player& player, Zone& zone, int32_t exp);

    // 전제: BASIC 레인(레벨을 잠금 없이 읽는다). shouldHealToFull 의 뜻은 CombatComponent::ApplyLevel.
    static CombatComponent::ResourceView ApplyLevelStats(Player& player, const bool shouldHealToFull);

    static void Rollback(Player& player, const Core::ITask& task, Core::RollbackUnitOfWork& sink);

    static void OutSnapshot(const Player& player, Common::Z2CPlayerSnapshot& snapshot);
};
