#include "pch.h"
#include "Player/PlayerCombat.h"

#include "Player/Player.h"
#include "Zone/Zone.h"

void PlayerCombat::Register(PlayerPacketDispatcher& packetDispatcher)
{
    packetDispatcher.Register(&PlayerCombat::HandleAttack);
}

void PlayerCombat::HandleAttack(const PlayerContext& context, const Common::C2ZAttack& packet)
{
    const auto spec = Common::SkillOf(packet.skill);
    const auto result = spec
        ? context.zone.ResolveAttack(context.player, packet.target, packet.skill, *spec, CombatModel::Clock::now())
        : std::unexpected(Common::EAttackReject::UnknownSkill);
    if (result)
    {
        return;   // 맞힌 결과는 대상 둘레에 이미 나갔다(공격한 사람도 그 둘레에 있다)
    }

    const Common::Z2CAttackRejected rejected{packet.target, packet.skill, result.error()};
    Common::AssertDirection<Common::Z2CAttackRejected, Common::EPacketDirection::Z2C>();
    context.zone.SendToClient(context.player.GetClientSessionId(), Common::Z2CAttackRejected::kPacketId,
                              Common::ToBytes(rejected));
}
