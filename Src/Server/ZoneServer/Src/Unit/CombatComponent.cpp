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

    // 읽기 잠금을 놓은 사이에 누가 일으켰으면 nullopt.
    const auto hp = self.WLock()->TryAutoRevive(context.now);
    if (!hp)
    {
        return;
    }

    // 죽은 지 정해진 시간이 지나 그 자리에서 일어났다.
    if (context.zone != nullptr)
    {
        context.zone->NotifyVisible(owner.GetUnitId(), Common::Z2CRespawnNotify{owner.GetUnitId(), owner.GetPosition(), *hp});
    }
}

void CombatComponent::HandleAttack(const PlayerContext& context, const Common::C2ZAttack& packet)
{
    // 여기는 1단계(판정)까지다. 맞으면 예약(시전 있는 기술은 시전 시작)만 되고, HP 는 존 틱에 깎이며 그때 대상 둘레에 알린다.
    // 거절이면 그 사람에게만 이유를 돌려준다.
    //
    // 플레이어가 쓸 수 있는 기술은 직업 줄(classes.csv skills)이 고른 것뿐이다. 그 밖의 번호(다른 직업 기술, 모르는 번호)는 UnknownSkill.
    // 피해는 그 사람 레벨의 attack_pct 를 곱한 값이다(Docs/levels.html). 레벨은 BASIC 전용 모델이라 이 레인에서 잠금 없이 읽고, 곱한 수치를 그대로 넘긴다 -- 시전·투사체는 수치를 값으로 들고 가므로 시전 중 레벨이 올라도 시작 때 수치로 맞는다.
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
