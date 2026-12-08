#include "pch.h"
#include "Unit/CombatComponent.h"

#include "Player/LevelModel.h"
#include "Player/Player.h"
#include "Zone/Zone.h"

void CombatComponent::RegisterHandlers(PlayerPacketDispatcher& packetDispatcher)
{
    packetDispatcher.Register(&CombatComponent::HandleAttack);
}

void CombatComponent::Tick(Core::RwLocked<CombatComponent>& self, Unit& owner, const UnitTickContext& context)
{
    if (!self->ShouldAutoRevive(context.now))
    {
        return;
    }

    // 읽기 잠금을 놓은 사이에 누가 일으켰을 수 있어 쓰기 잠금 안에서 다시 본다.
    const auto hp = self.WLock()->TryAutoRevive(context.now);
    if (!hp)
    {
        return;
    }

    // 전투 칸 잠금을 놓은 뒤에 이동 칸을 잡는다. 쓰러지기 전 받아들인 요청은 지워졌을 수 있어 부활 좌표에서 다시 잰다.
    const auto position = owner.Get<MoveComponent>().WLock()->ResetToPosition();
    if (context.zone != nullptr)
    {
        context.zone->NotifyVisible(owner.GetUnitId(), Common::Z2CRespawnNotify{owner.GetUnitId(), position, *hp});
    }
}

void CombatComponent::HandleAttack(const PlayerContext& context, const Common::C2ZAttack& packet)
{
    // 1단계(판정)까지다: HP 는 존 틱에 깎인다. 직업이 고른 기술 밖의 번호는 UnknownSkill.
    // 레벨은 BASIC 전용 모델이라 여기서 잠금 없이 읽는다. 곱한 수치를 값으로 넘겨 시전 중 레벨이 올라도 시작 때 수치로 맞는다.
    const auto* const classSkill = context.player.GetClassSpec().FindSkill(packet.skill);
    std::optional<Common::SkillSpec> spec;
    if (classSkill != nullptr)
    {
        spec = *classSkill;
        spec->damage = context.player.Get<LevelModel>().Spec().ScaleDamage(classSkill->damage);
    }
    const auto result = spec
        ? context.zone.Combat().RequestSkill(context.player, packet.target, *spec, Clock::now())
        : std::unexpected(Common::EAttackReject::UnknownSkill);
    if (result)
    {
        return;
    }

    const Common::Z2CAttackRejected rejected{packet.target, packet.skill, result.error()};
    Common::AssertDirection<Common::Z2CAttackRejected, Common::EPacketDirection::Z2C>();
    context.zone.SendToClient(context.player.GetClientSessionId(), Common::Z2CAttackRejected::kPacketId,
                              Common::ToBytes(rejected));
}
