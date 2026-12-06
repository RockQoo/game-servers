#pragma once

#include "Zone/SkillArea.h"

#include "Server/Common/Src/Combat.h"
#include "Server/Common/Src/Ids.h"
#include "Server/Common/Src/Packet/ZoneLinkPackets.h"

class Unit;
class Zone;

// 판정을 통과해 적용을 기다리는 적중 하나. 유닛은 포인터가 아니라 id 로 든다 -- 적용할 때 다시 찾아서, 그사이
// 존을 떠났거나 사라진 대상은 건너뛴다.
struct PendingHit final
{
    // 어디서 온 적중인가. 경계 너머 타격은 판정한 존과 체력을 깎는 존이 다르다(Docs/zone-boundary-combat.html).
    enum class ERoute : uint8_t
    {
        Local,      // 이 존 안의 공격자와 대상
        Outgoing,   // 이 존 사람이 옆 존 유닛(고스트)을 때렸다 -- 여기선 깎지 않고 고스트 조각에 실어 원래 존으로 보낸다
        Incoming,   // 옆 존이 판정해 보낸 타격 -- 사거리는 다시 보지 않고 깎는다
    };

    Common::UnitId attacker{};
    Common::UnitId target{};
    Common::SkillId skill{};
    int32_t damage{};
    std::chrono::steady_clock::time_point applyAt{};
    Common::Position attackerAt{};   // 사거리 판정에 쓴 위치(통지에 실려 클라이언트가 그린다)
    Common::Position targetAt{};
    ERoute route{ERoute::Local};
    bool projectile{};               // 날아가는 중이다 -- 쏜 뒤 공격자가 죽어도 닿는다
};

// 시전 중인 범위 기술 하나(한 대상 기술은 시전이 없다 -- SkillTable). 시전 시작 때 정한 조준(시전자 위치·조준점)을 끝까지 쓴다.
struct PendingCast final
{
    Common::UnitId caster{};
    std::weak_ptr<Unit> casterObject;   // 시전을 시작한 그 객체. 같은 id 로 다시 들어온 다른 객체에 시전을 넘기지 않는다(리뷰 R2)
    Common::UnitId target{};          // 대상 없는 기술(시전자 둘레 원)은 0
    Common::SkillSpec spec{};
    Common::Position casterAt{};      // 시전 시작 자리. 여기서 kCastMoveTolerance 넘게 움직이면 취소
    Common::Position aimAt{};         // 조준점(시전 시작 때 대상 위치를 사거리 안으로 당긴 것, 대상 없으면 시전자 자리)
    std::chrono::steady_clock::time_point fireAt{};
};

// 존 하나의 전투 처리기. 플레이어와 몬스터가 같은 길을 지난다. 기술 정의는 Shared/Data/skills.csv(Common::SkillSpec).
//
//   1단계 Request·RequestSkill  공격한 쪽의 주인 레인(플레이어 BASIC, 몬스터 TICK 병렬 틱). 공격자 생존 -> 대상(이 존 또는 고스트,
//                  자기 아님) -> 대상 생존 -> 사거리(+ 여유) -> 시전 중·쿨다운 순으로 본다. 쿨다운을 맨 뒤에 둬서 사거리 밖 같은
//                  헛손질이 쿨다운을 태우지 않는다. 통과하면
//                    한 대상 기술     적중 하나(투사체면 거리 / 속도 뒤). 시전이 없다(SkillTable 이 막는다)
//                    시전 없는 범위   바로 쏜다(Fire -> RequestArea). 맞힐 대상이 없어도 쿨다운은 쓴다(시전 기술과 같은 규칙)
//                    시전 있는 범위   시전자 둘레에 시전 시작(Z2CSkillNotify CastStart)을 알리고 시전 큐에 넣는다
//                  **통지가 큐 적재보다 먼저다**(시전 시작·투사체 출발 모두, 리뷰 C1-01). 큐에 먼저 넣으면 그 틈에 TICK 의 Resolve 가
//                  시전을 꺼내 취소(또는 적중을 적용)해 BROADCAST 레인에 결과가 예고보다 먼저 쌓일 수 있다. 큐에 들어가기 전엔
//                  취소·적용될 수 없으므로 예고가 언제나 먼저다.
//   시전 처리      존 틱(Resolve 맨 앞). 시전자가 죽었거나 존 이동 중이거나 움직였으면 취소(CastCancel), 때가 되면 쏜다.
//                  시전자가 컨테이너에 없거나 같은 id 의 다른 객체로 바뀌었으면(나갔다 다시 들어옴) 알리지 않고 버린다 -- 떠난
//                  시전자는 둘레가 없고, 새 객체의 시전 중 표시는 건드리지 않는다
//   자기 효과      RequestSkill 이 Self 기술(반사 처치)이면 쿨다운을 쓰고 효과를 켠 뒤 둘레에 EffectStart 를 알린다. 켜진 동안 이 존 몬스터의
//                  한 방은 2단계에서 막고 그 몬스터를 죽인다(ReflectKill, Docs/farming.html)
//   2단계 Resolve  존 틱(TICK, 유닛 병렬 틱이 끝난 뒤 하나의 스레드). 때가 된 적중만 꺼내 대상을 다시 찾고, 아직
//                  살아 있으면 HP 를 깎고 대상 둘레에 알린다. 몬스터는 이때 때린 사람을 기억한다. 적용 때 공격자가
//                  죽어 있으면 버린다(투사체는 이미 날아가고 있으므로 닿는다).
//
// 여러 대상(RequestArea): 모양(SkillArea) 안의 산 대상을 모양 중심에서 가까운 것부터 maxTargets 까지. 플레이어 기술은 몬스터만,
// 몬스터 기술은 플레이어만 맞힌다. 대상 찾기는 시전자 Near(3x3)다 -- 닿는 곳 + 여유가 시야 한 칸 이하(Combat.h).
//
// 여유(Common/Combat.h): 플레이어 공격은 사거리·모양에 지연 여유(kClientLagSlack), 경계 너머 대상(고스트)은 + 고스트 여유(kGhostRangeSlack).
//
// 경계 너머(Docs/zone-boundary-combat.html): 대상이 컨테이너에 없고 시야 격자에 고스트로 있으면 고스트 위치로 판정해 Outgoing 으로
// 넣는다. 2단계는 그것을 깎지 않고 Zone::ForwardHit 로 넘겨 고스트 조각에 싣는다. 옆 존이 보낸 타격은 EnqueueIncoming 이 Incoming 으로
// 넣고 2단계가 같은 길로 깎는다. 범위 기술이 경계를 넘어도 고스트마다 같은 길이다. 시전·투사체 통지는 시전자 둘레 통지라 시전자가
// 경계 띠 안이면 고스트 이벤트로 옆 존 관찰자에게도 간다.
//
// 큐는 여러 레인이 동시에 넣으므로 작은 뮤텍스로 지킨다. 꺼낼 때는 잠금 안에서 옮겨 담기만 하고, 적용·통지는 잠금 밖에서 한다.
class CombatResolver final
{
public:
    using Clock = std::chrono::steady_clock;

    explicit CombatResolver(Zone& zone) noexcept
        : _zone(zone)
    {
    }

    CombatResolver(const CombatResolver&) = delete;
    CombatResolver& operator=(const CombatResolver&) = delete;

    // 1단계, 한 대상(시전 없는 것). 통과하면 예약한 적중을 돌려준다(아직 HP 는 깎이지 않았다). 거절 이유는 돌려주기만 한다 --
    // 알릴지는 부른 쪽이 정한다. skill 은 쿨다운 칸이자 통지의 기술 번호다(몬스터 기본 공격은 Common::kMonsterAttackSkill).
    // 투사체(spec.projectileSpeed)면 거리 / 속도 뒤에 맞고, 둘레에 출발(Launch)을 알린다.
    [[nodiscard]] std::expected<PendingHit, Common::EAttackReject>
    Request(Unit& attacker, const Common::UnitId targetId, const Common::SkillId skill, const Common::SkillSpec& spec,
            const Clock::time_point now);

    // 1단계, 기술 하나(skills.csv 줄 -- 한 대상(시전 없음)·범위(시전 있음·없음)). 플레이어 공격 요청과 보스 광역이 부른다.
    // 대상 없는 기술(시전자 둘레 원)은 targetId 를 보지 않는다.
    [[nodiscard]] std::expected<void, Common::EAttackReject>
    RequestSkill(Unit& attacker, const Common::UnitId targetId, const Common::SkillSpec& spec, const Clock::time_point now);

    // 여러 대상 판정. targets 중 살아 있고 모양(area) 안인 것을 모양 중심에서 가까운 것부터 spec.maxTargets(0 = 제한 없음)까지 예약한다.
    // 대상이 고스트면 경계 너머 타격(Outgoing)이다. 예약한 수를 돌려준다.
    //   EAreaCooldown::UseIfHit     맞힐 대상이 있을 때만 쿨다운을 **한 번** 쓴다(0 이면 쿨다운도 쓰지 않는다 -- 빈 곳에 헛휘두르지 않는다)
    //   EAreaCooldown::AlreadyUsed  쓰는 순간(시전 시작 또는 시전 없는 범위의 요청) 이미 썼다(RequestSkill -- 대상이 없어도 쓴 것이다)
    enum class EAreaCooldown : uint8_t
    {
        UseIfHit,
        AlreadyUsed,
    };
    int32_t RequestArea(Unit& attacker, std::span<const Common::UnitId> targets, const Common::SkillId skill,
                        const Common::SkillSpec& spec, const SkillArea& area, const EAreaCooldown cooldown,
                        const Clock::time_point now);

    // 공격자 둘레 원(반지름 spec.range)으로 RequestArea(UseIfHit). 테스트가 모양 없이 여러 대상 판정을 본다.
    int32_t RequestArea(Unit& attacker, std::span<const Common::UnitId> targets, const Common::SkillId skill,
                        const Common::SkillSpec& spec, const Clock::time_point now);

    // 모양 안에 들 수 있는 대상 후보(시전자 Near 에서, 맞는 편·산 것만, 여유를 다 준 모양 안). RequestArea 가 다시 정확히 본다.
    [[nodiscard]] std::vector<Common::UnitId> CollectAreaTargets(const Unit& attacker, const SkillArea& area) const;

    // 2단계. **TICK 레인에서 유닛 틱이 끝난 뒤에만.** 시전을 먼저 처리하고(취소·쏘기), 적용 시각이 now 이하인 적중을 처리한다.
    void Resolve(const Clock::time_point now);

    // **TICK 레인.** 옆 존이 판정해 보낸 타격(고스트 조각의 hits). 다음 Resolve 에서 깎는다.
    void EnqueueIncoming(const Common::GhostHit& hit);

    [[nodiscard]] size_t GetPendingCount() const;
    [[nodiscard]] size_t GetCastingCount() const;

    // 옆 존이 보낸 타격 중 깎은 수, 대상이 없거나 존 이동 중이라 버린 수(결정 ③). TICK 레인만 쓴다. 꺼내면 0 으로.
    struct IncomingStats
    {
        uint64_t applied{};
        uint64_t dropped{};
    };
    [[nodiscard]] IncomingStats GetIncomingStats() const noexcept { return _incoming; }
    IncomingStats TakeIncomingStats() noexcept { return std::exchange(_incoming, {}); }

    // 시전 집계(10초마다 로그). TICK 레인만 쓴다(시작은 BASIC 에서도 세므로 원자 값).
    struct CastStats
    {
        uint64_t started{};
        uint64_t fired{};
        uint64_t canceled{};
    };
    CastStats TakeCastStats() noexcept;

    // 반사 처치로 죽인 몬스터 수(10초 로그). TICK 레인만 쓴다. 꺼내면 0 으로.
    uint64_t TakeReflectKills() noexcept { return std::exchange(_reflectKills, 0); }

private:
    // 조준한 대상. 이 존 유닛이면 Local, 고스트면 Outgoing.
    struct Aim
    {
        Common::Position at{};
        PendingHit::ERoute route{PendingHit::ERoute::Local};
    };

    // 대상 찾기와 사거리(+ 여유). 거절 이유 순서는 대상 -> 대상 생존 -> 사거리.
    [[nodiscard]] std::expected<Aim, Common::EAttackReject>
    FindAim(const Unit& attacker, const Common::UnitId targetId, const float range) const;

    // 범위 기술을 쏜다(시전이 끝났거나 시전이 없다): 조준대로 모양을 놓고 RequestArea. 쿨다운은 이미 썼다.
    void Fire(Unit& attacker, const PendingCast& cast, const Clock::time_point now);

    // 시전 하나를 처리한다(취소하거나 때가 됐으면 쏜다). 끝났으면 true, 아직 시전 중이면 false.
    [[nodiscard]] bool ResolveCast(const PendingCast& cast, const Clock::time_point now);

    // _castsInResolve 에 남은 시전(아직 시전 중)을 _casts 맨 앞으로 되돌리고 버퍼를 비운다.
    void RequeueCasts();

    // 쓰러뜨린 한 방 뒤(TICK). 사망 로그, 몬스터면 룻 떨어뜨리기와 처치자 즉시 지급 제안(Zone::OfferKillLoot).
    void OnKilled(const Unit& target, const Common::UnitId killer, const Common::SkillId skill, const PendingHit::ERoute route,
                  const bool byReflect, const Clock::time_point now);

    // 반사 처치(TICK): 플레이어에게 온 몬스터의 한 방을 막고(피해 0 통지) 그 몬스터를 죽인다. 처치자 = 그 플레이어.
    // reflectSkill·playerHp 는 그 플레이어 전투 칸에서 한 번에 읽은 값(살아 있고 켜져 있음, CombatComponent::GetReflectView).
    void ReflectKill(const Unit& player, Unit& monster, const PendingHit& hit, const Common::SkillId reflectSkill,
                     const int32_t playerHp, const Clock::time_point now);

    void PushHit(const PendingHit& hit);
    void NotifySkill(const Common::UnitId caster, const Common::Z2CSkillNotify& notify) const;

    Zone& _zone;

    mutable std::mutex _pendingMutex;
    std::vector<PendingHit> _pending;

    mutable std::mutex _castMutex;
    std::vector<PendingCast> _casts;
    std::vector<PendingCast> _castsInResolve;   // TICK 만. Resolve 가 _casts 와 바꿔 들고 처리하는 버퍼(용량을 틱마다 다시 잡지 않게, 리뷰 C1-08)

    IncomingStats _incoming;
    std::atomic<uint64_t> _castsStarted{};
    uint64_t _castsFired{};
    uint64_t _castsCanceled{};
    uint64_t _reflectKills{};
};
