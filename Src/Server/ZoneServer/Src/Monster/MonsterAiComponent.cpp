#include "pch.h"
#include "Monster/MonsterAiComponent.h"

#include "Unit/CombatComponent.h"
#include "Unit/MoveComponent.h"
#include "Unit/Unit.h"
#include "Zone/Zone.h"

namespace
{
    // 병렬 틱 안이다: 격자는 이 동안 아무도 쓰지 않고(쓰기는 틱 뒤), 남의 유닛은 칸(이동·전투)을 잠깐씩 읽기만 한다.
    // 공격은 판정(1단계)까지만, HP 는 틱 뒤 CombatResolver 가 깎는다.
    class ZoneMonsterWorld final : public IMonsterWorld
    {
    public:
        ZoneMonsterWorld(Zone& zone, Unit& self, const CombatComponent::Clock::time_point now) noexcept
            : _zone(zone)
            , _self(self)
            , _now(now)
        {
        }

        [[nodiscard]] std::optional<TargetView> FindTarget(const Common::UnitId target) const override
        {
            // 존 이동 중인 사람은 곧 사라지므로 놓아 준다.
            const auto unit = _zone.Units().FindUnit(target);
            if (!unit || !unit->IsPlayer() || unit->IsCrossingZone())
            {
                return std::nullopt;
            }
            return TargetView{unit->GetPosition(), !unit->IsDead()};
        }

        [[nodiscard]] std::optional<Common::UnitId> FindNearestPlayer(const Common::Position from,
                                                                    const float radius) const override
        {
            // 3x3 칸 밖은 어그로 반경(12)보다 멀다.
            // Near() 로 받지 않는다: 몬스터마다 틱마다 둘레 전부를 shared_ptr 로 복사하면 워커끼리 같은 control block 을
            // 두드려 병렬 틱이 직렬보다 CPU 를 몇 배 쓴다(자세히: Docs/thread-tuning.html). 격자 잠금 안에서는 종류(불변)만 보고
            // 플레이어만 raw 포인터로 모은다 -- 병렬 틱 동안 격자는 바뀌지 않고 유닛은 틱 끝까지 산다(UnitContainer 지연 파괴).
            thread_local std::vector<const Unit*> t_nearPlayers;
            t_nearPlayers.clear();
            _zone.Aoi()->ForEachNear(_self.GetUnitId(), [](const Unit& unit)
            {
                if (unit.IsPlayer())
                {
                    t_nearPlayers.push_back(&unit);
                }
            });

            // 거리를 먼저 본다: 어그로 밖 플레이어는 칸을 하나도 잠그지 않는다(위치는 원자값 사본, 전투 칸은 반경 안일 때만).
            std::optional<Common::UnitId> best;
            float bestDistance = radius;
            for (const Unit* const unit : t_nearPlayers)
            {
                if (unit->IsCrossingZone())
                {
                    continue;
                }
                const auto position = unit->GetPositionUnlocked();
                if (const float distance = std::hypot(position.x - from.x, position.y - from.y);
                    distance <= bestDistance && !unit->IsDead())
                {
                    bestDistance = distance;
                    best = unit->GetUnitId();
                }
            }
            return best;
        }

        bool TryAttack(const Common::UnitId target, const Common::SkillId skill, const Common::SkillSpec& spec) override
        {
            return _zone.Combat().Request(_self, target, skill, spec, _now).has_value();
        }

        [[nodiscard]] bool IsSkillReady(const Common::SkillSpec& spec) const override
        {
            return _self.Get<CombatComponent>()->IsSkillReady(spec.id, _now);
        }

        int32_t AttackArea(const Common::SkillSpec& spec) override
        {
            // 대상 찾기는 전투 처리기와 같은 길(시전자 Near, 이 존 플레이어만)이다.
            const auto at = _self.GetPosition();
            const auto area = SkillArea::For(spec, at, at);
            const auto inside = static_cast<int32_t>(_zone.Combat().CollectAreaTargets(_self, area, at).size());
            if (inside == 0 || !_zone.Combat().RequestSkill(_self, Common::UnitId{}, spec, _now))
            {
                return 0;
            }
            return inside;
        }

        void CallForHelp(const Common::UnitId target, const float radius) override
        {
            const auto self = _self.GetPosition();
            // 목록을 먼저 받는다: 범위 for 의 범위 식에서 잠그면 C++23(P2718)에선 루프 끝까지 격자를 쥔다.
            const auto nearUnits = _zone.Aoi()->Near(_self.GetUnitId());
            for (const auto& unit : nearUnits)
            {
                // 자기는 대상이 있어 어차피 부름을 버리지만 잠금 한 번을 아끼려고 건너뛴다.
                if (unit.get() == &_self || unit->GetType() != Unit::EType::Monster
                    || unit->GetVariant() != _self.GetVariant() || unit->IsDead())
                {
                    continue;
                }
                const auto at = unit->GetPosition();
                if (std::hypot(at.x - self.x, at.y - self.y) <= radius)
                {
                    _zone.RequestAssist(unit->GetUnitId(), target);
                }
            }
        }

        void MoveTo(const Common::Position position) override
        {
            // 몬스터는 존 이동이 없다. 줄(leash) 안이라 보통은 걸리지 않는다.
            const auto& def = _zone.GetDef();
            constexpr float kEdge = 0.01f;
            const Common::Position clamped{std::clamp(position.x, def.xMin, def.xMax - kEdge),
                                           std::clamp(position.y, def.yMin, def.yMax - kEdge)};

            // 통지는 틱 끝에 플레이어 이동과 같은 통으로 나간다(Zone::UpdateAoi).
            _self.Get<MoveComponent>().WLock()->Teleport(clamped.x, clamped.y);
        }

    private:
        Zone& _zone;
        Unit& _self;
        const CombatComponent::Clock::time_point _now;
    };
}

void MonsterAiComponent::OnTick(Unit& owner, const UnitTickContext& context)
{
    if (context.zone == nullptr)
    {
        return;
    }

    ZoneMonsterWorld world(*context.zone, owner, context.now);
    // 잠금 한 번
    const auto state = owner.Get<CombatComponent>()->GetStateView();
    const Senses senses{owner.GetPosition(), state.hp.IsDead(), context.deltaSeconds, state.hp.Ratio(),
                        state.isCasting};

    const auto activity = Tick(world, senses);
    if (activity != _lastActivity)
    {
        LOG.Debug(ELogCategory::Zone, "몬스터 행동 바뀜")
            .KV("Zone", context.zone->GetZoneId()).KV("UnitId", owner.GetUnitId())
            .KV("From", std::to_underlying(_lastActivity)).KV("To", std::to_underlying(activity))
            .KV("Target", _target);
        _lastActivity = activity;
    }
}

EMonsterActivity MonsterAiComponent::Tick(IMonsterWorld& world, const Senses& senses)
{
    if (_knockedLeft > 0.0f && !senses.isDead)
    {
        _knockedLeft -= senses.deltaSeconds;
        return EMonsterActivity::Knocked;
    }
    _knockedLeft = 0.0f;

    Context context{*this, world, senses};
    TreeFor(_spec.ai)(context);
    return context.activity;
}
