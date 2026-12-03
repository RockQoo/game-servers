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

    int32_t hp = 0;
    {
        auto combat = self.WLock();
        if (!combat->ShouldAutoRevive(context.now))
        {
            return;
        }
        combat->Revive();
        hp = combat->GetHp();
    }

    // 죽은 지 정해진 시간이 지나 그 자리에서 일어났다.
    if (context.zone != nullptr)
    {
        context.zone->NotifyVisible(owner.GetUnitId(), Common::Z2CRespawnNotify{owner.GetUnitId(), owner.GetPosition(), hp});
    }
}

void CombatComponent::HandleAttack(const PlayerContext& context, const Common::C2ZAttack& packet)
{
    // 여기는 1단계(판정)까지다. 맞으면 예약만 되고, HP 는 다음 존 틱에 깎이며 그때 대상 둘레에 알린다.
    // 거절이면 그 사람에게만 이유를 돌려준다.
    const auto spec = Common::SkillOf(packet.skill);
    const auto result = spec
        ? context.zone.Combat().Request(context.player, packet.target, packet.skill, *spec, Clock::now())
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
