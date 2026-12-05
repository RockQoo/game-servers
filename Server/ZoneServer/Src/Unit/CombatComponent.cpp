#include "pch.h"
#include "Unit/CombatComponent.h"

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
    // 여기는 1단계(판정)까지다. 맞으면 예약만 되고, HP 는 다음 존 틱에 깎이며 그때 대상 둘레에 알린다.
    // 거절이면 그 사람에게만 이유를 돌려준다.
    //
    // 플레이어가 쓸 수 있는 기술은 직업의 기본 공격 하나다(classes.csv). 그 밖의 기술(기사의 원거리, 모르는 번호)은 UnknownSkill.
    const auto& classSpec = context.player.GetClassSpec();
    const auto result = packet.skill == classSpec.attackSkill
        ? context.zone.Combat().Request(context.player, packet.target, packet.skill, classSpec.attack, Clock::now())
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
