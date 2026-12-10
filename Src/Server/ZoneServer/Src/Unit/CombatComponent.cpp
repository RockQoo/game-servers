#include "pch.h"
#include "Unit/CombatComponent.h"

#include "Player/LevelModel.h"
#include "Player/Player.h"
#include "Zone/Zone.h"

void CombatComponent::RegisterHandlers(PlayerPacketDispatcher& packetDispatcher)
{
    packetDispatcher.Register(&CombatComponent::HandleAttack);
}

void CombatComponent::SendMp(const Zone& zone, const Unit& owner, const MpView mp)
{
    // 존 이동 중에는 보내지 않는다: 옛 존 값이 다른 서버 연결로 새 존의 입장 MP 보다 늦게 닿을 수 있다(새 존이 입장 뒤 보낸다).
    if (mp.maxMp <= 0 || !owner.IsPlayer() || owner.IsCrossingZone())
    {
        return;
    }
    const Common::Z2CMpNotify notify{.mp = mp.mp, .maxMp = mp.maxMp, .seq = mp.seq, .zoneId = zone.GetZoneId()};
    Common::AssertDirection<Common::Z2CMpNotify, Common::EPacketDirection::Z2C>();
    zone.SendToClient(owner.GetClientSessionId(), Common::Z2CMpNotify::kPacketId, Common::ToBytes(notify));
}

void CombatComponent::NotifyHp(const Zone& zone, const Unit& owner, const HpView hp)
{
    const Common::Z2CHpNotify notify{.unitId = owner.GetUnitId(), .hp = hp.hp, .maxHp = hp.maxHp, .zoneId = zone.GetZoneId()};
    Common::AssertDirection<Common::Z2CHpNotify, Common::EPacketDirection::Z2C>();
    // 본인도 묶음으로 보낸다: 직접 보내면 아직 묶음에 남은 피격 통지(targetHp)를 앞질러 받는 쪽에 물약 전 값이 남는다.
    // 그래서 결과 패킷보다 늦게, 옛 존 것은 존 이동 뒤에 닿을 수 있어 zoneId 를 싣는다. 재현: ZoneFlowWireTest
    auto sessions = zone.SessionsNear(owner.GetUnitId());
    // 들어온 틱의 시야 갱신 전이면 둘레 목록에 아직 없다: 본인은 늘 받는다.
    if (owner.IsPlayer() && !owner.IsCrossingZone() && !std::ranges::contains(sessions, owner.GetClientRoute()))
    {
        sessions.push_back(owner.GetClientRoute());
    }
    zone.FanoutTo(std::move(sessions), Common::Z2CHpNotify::kPacketId, Common::ToBytes(notify));
}

void CombatComponent::SendOwnResources(const Zone& zone, const Unit& owner)
{
    if (!owner.IsPlayer() || owner.IsCrossingZone())
    {
        return;
    }
    const auto resource = owner.Get<CombatComponent>()->GetResourceView();
    const Common::Z2CHpNotify hp{.unitId = owner.GetUnitId(), .hp = resource.hp.hp, .maxHp = resource.hp.maxHp,
                                 .zoneId = zone.GetZoneId()};
    Common::AssertDirection<Common::Z2CHpNotify, Common::EPacketDirection::Z2C>();
    // HP 도 묶음으로 보낸다: 같은 존에 다시 들어오면 존 번호가 같아 받는 쪽이 못 거르므로, 묶음에 남은 옛 HP 가 이것보다 먼저 나가야 한다.
    // 재현: ZoneFlowWireTest.ReturnedEntryAfterAPotionLeavesTheCurrentHpLast
    zone.FanoutTo({owner.GetClientRoute()}, Common::Z2CHpNotify::kPacketId, Common::ToBytes(hp));
    SendMp(zone, owner, resource.mp);
}

void CombatComponent::Tick(Core::RwLocked<CombatComponent>& self, Unit& owner, const UnitTickContext& context)
{
    // 둘 다 읽기 잠금으로 먼저 거른다: 대부분의 틱은 할 일이 없다.
    const auto [revive, regen] = self->GetTickDue(context.now);
    if (revive)
    {
        TickRevive(self, owner, context);
    }
    else if (regen && context.zone != nullptr)
    {
        TickRegen(self, owner, *context.zone, context.now);
    }
}

void CombatComponent::TickRevive(Core::RwLocked<CombatComponent>& self, Unit& owner, const UnitTickContext& context)
{
    // 읽기 잠금을 놓은 사이에 누가 일으켰을 수 있어 쓰기 잠금 안에서 다시 본다.
    const auto revived = self.WLock()->TryAutoRevive(context.now);
    if (!revived)
    {
        return;
    }

    // 전투 칸 잠금을 놓은 뒤에 이동 칸을 잡는다. 쓰러지기 전 받아들인 요청은 지워졌을 수 있어 부활 좌표에서 다시 잰다.
    const auto position = owner.Get<MoveComponent>().WLock()->ResetToPosition();
    if (context.zone != nullptr)
    {
        context.zone->NotifyVisible(owner.GetUnitId(), Common::Z2CRespawnNotify{owner.GetUnitId(), position, revived->hp.hp});
        SendMp(*context.zone, owner, revived->mp);
    }
}

void CombatComponent::TickRegen(Core::RwLocked<CombatComponent>& self, Unit& owner, const Zone& zone, const Clock::time_point now)
{
    const auto interval = zone.GetLimits().regenIntervalMs;
    if (interval <= 0)
    {
        return;
    }
    const auto regen = self.WLock()->TryRegen(now, std::chrono::milliseconds{interval});
    if (!regen)
    {
        return;
    }
    if (regen->hpChanged)
    {
        NotifyHp(zone, owner, regen->now.hp);
    }
    if (regen->mpChanged)
    {
        SendMp(zone, owner, regen->now.mp);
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
        if (spec->mpCost > 0)
        {
            CombatComponent::SendMp(context.zone, context.player, context.player.Get<CombatComponent>()->GetMpView());
        }
        return;
    }

    const Common::Z2CAttackRejected rejected{packet.target, packet.skill, result.error()};
    Common::AssertDirection<Common::Z2CAttackRejected, Common::EPacketDirection::Z2C>();
    context.zone.SendToClient(context.player.GetClientSessionId(), Common::Z2CAttackRejected::kPacketId,
                              Common::ToBytes(rejected));
}
