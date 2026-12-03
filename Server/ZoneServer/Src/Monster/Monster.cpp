#include "pch.h"
#include "Monster/Monster.h"

#include "Zone/Zone.h"

namespace
{
    // 두뇌가 보는 세계를 존 위에 잇는다. 틱 한 번 동안만 산다.
    //
    // **병렬 틱 안이다.** 격자는 이 동안 아무도 쓰지 않고(쓰기는 틱이 끝난 뒤), 남의 유닛은 위치를 읽고
    // HP 를 깎는 것(원자)만 한다. 격자 읽기와 남의 위치 읽기를 겹쳐 잡지 않는다(Near 는 사본을 돌려준다).
    class ZoneMonsterWorld final : public IMonsterWorld
    {
    public:
        ZoneMonsterWorld(Zone& zone, Monster& self, const CombatModel::Clock::time_point now) noexcept
            : _zone(zone)
            , _self(self)
            , _now(now)
        {
        }

        [[nodiscard]] std::optional<TargetView> FindTarget(const Common::UnitId target) const override
        {
            // 몬스터는 플레이어만 쫓는다. 존 이동 중인 사람은 곧 사라지므로 놓아 준다.
            const auto unit = _zone.Units().FindUnit(target);
            if (!unit || !unit->IsPlayer() || unit->IsCrossingZone())
            {
                return std::nullopt;
            }
            return TargetView{unit->GetPosition(), !unit->Combat().IsDead()};
        }

        [[nodiscard]] std::optional<Common::UnitId> FindNearestPlayer(const Common::Position from,
                                                                    const float radius) const override
        {
            // 둘레 3x3 칸 밖은 어그로 반경(12)보다 멀어서 볼 필요가 없다.
            const auto nearUnits = _zone.Aoi()->Near(_self.GetUnitId());

            std::optional<Common::UnitId> best;
            float bestDistance = radius;
            for (const auto& unit : nearUnits)
            {
                if (!unit->IsPlayer() || unit->IsCrossingZone() || unit->Combat().IsDead())
                {
                    continue;
                }
                const auto position = unit->GetPosition();
                if (const float distance = std::hypot(position.x - from.x, position.y - from.y); distance <= bestDistance)
                {
                    bestDistance = distance;
                    best = unit->GetUnitId();
                }
            }
            return best;
        }

        bool Attack(const Common::UnitId target) override
        {
            return _zone.ResolveAttack(_self, target, Common::ESkill::Melee, _self.GetBrain().GetSpec().bite, _now)
                .has_value();
        }

        void MoveTo(const Common::Position position) override
        {
            // 존 밖으로 나가지 않는다 -- 몬스터는 존 이동이 없다. 줄(leash) 안이라 보통은 걸리지 않는다.
            const auto& def = _zone.GetDef();
            constexpr float kEdge = 0.01f;
            const Common::Position clamped{std::clamp(position.x, def.xMin, def.xMax - kEdge),
                                           std::clamp(position.y, def.yMin, def.yMax - kEdge)};

            _self.Get<MoveComponent>().WLock()->Teleport(clamped.x, clamped.y);
            _zone.NotifyNear(_self.GetUnitId(), Common::Z2CMoveNotify{_self.GetUnitId(), clamped});
        }

        void Respawn(const Common::Position home) override
        {
            _self.Combat().Revive();
            _self.Get<MoveComponent>().WLock()->Teleport(home.x, home.y);
            _zone.NotifyNear(_self.GetUnitId(), Common::Z2CRespawnNotify{_self.GetUnitId(), home, _self.Combat().GetHp()});
        }

    private:
        Zone& _zone;
        Monster& _self;
        const CombatModel::Clock::time_point _now;
    };
}

Monster::Monster(const Common::UnitId unitId, const Common::ZoneId zoneId, const Common::Position home,
                 const MonsterSpec& spec)
    : Unit(unitId, Unit::EType::Monster, zoneId, home.x, home.y, spec.maxHp)
    , _brain(home, spec)
{
}

void Monster::Tick(const UnitTickContext& context)
{
    if (context.zone == nullptr)
    {
        return;
    }

    ZoneMonsterWorld world(*context.zone, *this, context.now);
    const MonsterBrain::Senses senses{
        GetPosition(),
        Combat().IsDead(),
        Combat().CanRevive(context.now, _brain.GetSpec().respawnDelay),
        context.deltaSeconds,
    };

    const auto activity = _brain.Tick(world, senses);
    if (activity != _lastActivity)
    {
        LOG.Debug(ELogCategory::Zone, "몬스터 행동 바뀜")
            .KV("Zone", context.zone->GetZoneId()).KV("UnitId", GetUnitId())
            .KV("From", std::to_underlying(_lastActivity)).KV("To", std::to_underlying(activity))
            .KV("Target", _brain.GetTarget());
        _lastActivity = activity;
    }
}
