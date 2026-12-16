#pragma once

#include "Unit/Unit.h"
#include "Zone/SkillArea.h"

#include "Server/Common/Src/Combat.h"
#include "Server/Common/Src/Ids.h"
#include "Server/Common/Src/Packet/ZoneLinkPackets.h"

class Zone;

// 유닛은 id 로 든다: 적용할 때 다시 찾아 그사이 떠났거나 사라진 대상은 건너뛴다.
struct PendingHit final
{
    // 경계 너머 타격은 판정한 존과 체력을 깎는 존이 다르다(Docs/zone-boundary-combat.html).
    enum class ERoute : uint8_t
    {
        Local,
        // 고스트를 때렸다: 여기선 깎지 않고 고스트 조각에 실어 원래 존으로 보낸다
        Outgoing,
        // 옆 존이 판정해 보낸 타격: 사거리를 다시 보지 않고 깎는다
        Incoming,
    };

    Common::UnitId attacker{};
    Common::UnitId target{};
    Common::SkillId skill{};
    int32_t damage{};
    std::chrono::steady_clock::time_point applyAt{};
    // 사거리 판정에 쓴 위치(통지에 실려 클라이언트가 그린다)
    Common::Position attackerAt{};
    Common::Position targetAt{};
    ERoute route{ERoute::Local};
    // 쏜 뒤 공격자가 죽어도 닿는다
    bool isProjectile{};
    // 기술 표 값(Incoming 은 0 -- KnockBack). 여러 번 때리는 기술은 마지막 타격에만 싣는다
    float knockback{};
    // 미는 방향의 기준(여기서 지금 대상 쪽으로 민다). 원 모양은 원 중심, 그 밖은 공격자 위치
    Common::Position knockFrom{};
    // 시전의 남은 타격(연쇄): 공격자가 쓰러지거나 떠나거나 존 이동을 시작하면 버린다
    bool shouldStopWithCaster{};
    // shouldStopWithCaster 일 때만: 같은 id 로 다시 들어온 다른 객체를 떠나지 않은 시전자로 보지 않게
    Unit::WPtr casterObject;
};

// 범위 기술만(한 대상 기술은 시전이 없다). 시전 시작 때 정한 조준을 끝까지 쓴다.
// 시전(castEndAt 까지, 움직이면 취소) -> 동작(타격 시각마다 모양 안 대상을 다시 찾아 판정, 쓰러지거나 존을 옮기면 남은 타격 없음).
struct PendingCast final
{
    Common::UnitId caster{};
    // 같은 id 로 다시 들어온 다른 객체에 시전을 넘기지 않게
    Unit::WPtr casterObject;
    // 대상 없는 기술(시전자 둘레 원)은 0
    Common::UnitId target{};
    // 돌진(Charge)이 닿으면 첫 타격 시각을 당긴 사본이다(RequestSkill)
    Common::SkillSpec spec{};
    // 여기서 kCastMoveTolerance 넘게 움직이면 취소. 돌진 기술은 돌진이 끝난 자리(모양의 시작)
    Common::Position casterAt{};
    // 사거리 안으로 당긴 대상 위치. 대상 없는 원(시전자 둘레)은 시전자 자리, 대상 없는 조준 기술은 보는 방향으로 range 앞
    Common::Position aimAt{};
    // 시전이 끝나 동작을 시작하는 때. 타격 시각(spec.HitTimeMs)은 여기서 잰다
    std::chrono::steady_clock::time_point castEndAt{};
    // 다음에 쏠 타격(spec.HitCount() 이면 끝)
    uint8_t nextHit{};
    // 시전이 끝나 동작 중이다(이제 움직여도 취소하지 않는다)
    bool isSwinging{};
};

// 전투 두 단계(Docs/combat-sync.html): 1단계 Request·RequestSkill 은 공격한 쪽의 주인 레인(플레이어 BASIC, 몬스터 TICK 병렬 틱),
// 2단계 Resolve 는 존 틱(병렬 틱 뒤 한 스레드)이다. 쿨다운은 판정 맨 뒤라 사거리 밖 같은 헛손질이 쿨다운을 태우지 않는다.
// 통지(시전 시작·투사체 출발)가 큐 적재보다 먼저다: 큐에 들어가면 Resolve 가 언제든 꺼내 결과가 예고보다 먼저 쌓일 수 있다.
// 큐는 여러 레인이 넣어 작은 뮤텍스로 지키고,
// 꺼낼 때 잠금 안에서 옮겨 담기만 하고 적용·통지는 잠금 밖에서 한다.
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

    // 1단계, 한 대상. 거절 이유는 돌려주기만 하고 알릴지는 부른 쪽이 정한다.
    // skill 은 쿨다운 칸이자 통지의 기술 번호다(몬스터 기본 공격은 Common::kMonsterAttackSkill).
    // 사거리는 지금 한 번 보고, 타격 시각(spec.HitTimeMs)마다 적중 하나씩 넣는다. 돌려주는 것은 첫 타격이다.
    [[nodiscard]] std::expected<PendingHit, Common::EAttackReject>
    Request(Unit& attacker, const Common::UnitId targetId, const Common::SkillId skill, const Common::SkillSpec& spec,
            const Clock::time_point now);

    // 1단계, 기술 하나(한 대상·범위·자기 효과). 대상 없는 기술은 targetId 를 보지 않는다.
    // 조준 기술(부채꼴·직선·원+대상)은 targetId 가 0 이면 aimDir(길이 1, SkillArea::IsUnitDirection) 쪽으로 쓴다 -- 방향도 없으면 NoTarget.
    [[nodiscard]] std::expected<void, Common::EAttackReject> RequestSkill(Unit& attacker, const Common::UnitId targetId,
                                                                          const Common::SkillSpec& spec,
                                                                          const Clock::time_point now,
                                                                          const Common::Direction aimDir = {});

    // 모양 중심에서 가까운 것부터 spec.maxTargets(0 = 제한 없음)까지 예약하고 그 수를 돌려준다. 고스트 대상은 Outgoing.
    //   UseIfHit     맞힐 대상이 있을 때만 쿨다운을 한 번 쓴다
    //   AlreadyUsed  RequestSkill 이 시작 때 이미 썼다(대상이 없어도 쓴 것이다)
    enum class EAreaCooldown : uint8_t
    {
        UseIfHit,
        AlreadyUsed,
    };
    // isLastHit 가 아니면 밀지 않는다(여러 번 때리는 기술은 마지막 타격에만 넉백).
    int32_t RequestArea(Unit& attacker, std::span<const Common::UnitId> targets, const Common::SkillId skill,
                        const Common::SkillSpec& spec, const SkillArea& area, const EAreaCooldown cooldown,
                        const Clock::time_point now, const bool isLastHit = true);

    // 공격자 둘레 원(반지름 spec.range), UseIfHit. 테스트가 모양 없이 여러 대상 판정을 본다.
    int32_t RequestArea(Unit& attacker, std::span<const Common::UnitId> targets, const Common::SkillId skill,
                        const Common::SkillSpec& spec, const Clock::time_point now);

    // 후보만 고른다(여유를 다 준 모양). RequestArea 가 다시 정확히 본다. casterAt = 모양을 잰 시전자 자리(고정 조준이면 시작 자리).
    [[nodiscard]] std::vector<Common::UnitId> CollectAreaTargets(const Unit& attacker, const SkillArea& area,
                                                                 const Common::Position casterAt) const;

    // 2단계. TICK 레인에서 유닛 틱이 끝난 뒤에만. 시전을 먼저 처리해 쏜 적중이 같은 틱에 들어간다.
    void Resolve(const Clock::time_point now);

    // TICK 레인. 다음 Resolve 에서 깎는다.
    void EnqueueIncoming(const Common::GhostHit& hit);

    [[nodiscard]] size_t GetPendingCount() const;
    [[nodiscard]] size_t GetCastingCount() const;

    // TICK 레인만 쓴다.
    struct IncomingStats
    {
        uint64_t applied{};
        uint64_t dropped{};
    };
    [[nodiscard]] IncomingStats GetIncomingStats() const noexcept { return _incoming; }
    IncomingStats TakeIncomingStats() noexcept { return std::exchange(_incoming, {}); }

    // 시작(_castsStarted)은 RequestSkill 을 부르는 BASIC·병렬 틱에서 세서 원자값이고 나머지는 TICK 레인만 쓴다.
    struct CastStats
    {
        uint64_t started{};
        uint64_t fired{};
        uint64_t canceled{};
    };
    CastStats TakeCastStats() noexcept;

    // TICK 레인만 쓴다.
    uint64_t TakeReflectKills() noexcept { return std::exchange(_reflectKills, 0); }
    uint64_t TakeDodgedHits() noexcept { return std::exchange(_dodgedHits, 0); }

private:
    struct Aim
    {
        Common::Position at{};
        PendingHit::ERoute route{PendingHit::ERoute::Local};
    };

    // 모양 안에 든 대상(살아 있는 이 존 유닛 또는 고스트). slack = 그 대상에 준 여유(고스트는 + kGhostRangeSlack).
    struct AreaCandidate
    {
        Common::UnitId id;
        Common::Position at;
        PendingHit::ERoute route;
        float fromOrigin;
        float slack;
    };

    // 모양 중심(직선은 시작)에서 가까운 순서. 같은 거리면 id 순서라 실행마다 같다.
    [[nodiscard]] std::vector<AreaCandidate> PickTargets(const Unit& attacker, std::span<const Common::UnitId> targets,
                                                         const SkillArea& area) const;
    // 살아 있고 모양 안이면 후보(고스트는 여유를 더한다).
    [[nodiscard]] std::optional<AreaCandidate> FindCandidate(Common::UnitId targetId, const SkillArea& area,
                                                             float lagSlack) const;

    // 직선 투사체: 쏘는 지금 직선 위 대상을 정해(관통이 아니면 처음 닿는 하나) 거리 / 속도 뒤에 맞힌다(샌드박스 판정과 같다).
    void FireProjectiles(Unit& attacker, const PendingCast& cast, const bool isLastHit, const Clock::time_point now);
    void NotifyLaunch(Common::UnitId caster, const Common::SkillSpec& spec, const SkillArea& area,
                      std::span<const AreaCandidate> hits) const;
    void FireProjectile(const Unit& attacker, const Common::SkillSpec& spec, const SkillArea& area,
                        const bool isLastHit, const Clock::time_point now);

    // 연쇄: 보는 쪽 부채꼴 안 가장 가까운 대상 -> 앞 대상에서 chainRange 안 가장 가까운 다음 대상, 모두 시전자에서 range 안.
    // 대상마다 한 번만 맞아 넉백도 대상마다, 기준은 시전자다(앞 대상 자리가 아니다).
    void FireChain(Unit& attacker, const PendingCast& cast, const Clock::time_point now);
    // 컨테이너의 지금 객체가 unit 일 때만 채운다(아니면 빈 값 -- 떠난 시전자로 버리게).
    [[nodiscard]] Unit::WPtr FindContainedObject(const Unit& unit) const;
    [[nodiscard]] std::vector<AreaCandidate> PickChain(const Unit& attacker, const PendingCast& cast) const;

    // 돌진: 보는 방향으로 moveDistance, 앞 대상에 닿으면(kLungeContactDistance) 그 앞에서 멈춘다. 옮겼으면 cast 의 시작·조준을
    // 도착 자리로 옮기고, Charge 가 닿았으면 첫 타격을 닿는 순간으로 당긴다.
    void Lunge(Unit& caster, PendingCast& cast, const Clock::time_point now);
    struct LungeStop
    {
        float travel;
        bool isTouching;
    };
    // 보는 방향 dir 로 가다 앞 대상에 닿으면 멈추는 거리. 고스트도 막는다(경계 너머 몬스터).
    [[nodiscard]] LungeStop FindLungeStop(const Unit& caster, Common::Position from, float dirX, float dirY,
                                          float moveDistance) const;

    // 서버가 시전자를 옮긴다(넉백과 같은 ForcePosition: 본인이 되보낼 때까지 그 전 이동을 버린다). 존 안으로 자른 도착 자리를 둘레에
    // Z2CSkillNotify Move 로 알리고 돌려준다. 못 옮기면(방향 없음·제자리) from 그대로이고 알리지 않는다.
    Common::Position MoveCaster(Unit& caster, const Common::SkillSpec& spec, const Common::UnitId target,
                                const Common::Position from, const Common::Position to, const Clock::time_point now);

    // 거절 이유 순서는 대상 -> 대상 생존 -> 사거리.
    [[nodiscard]] std::expected<Aim, Common::EAttackReject>
    FindAim(const Unit& attacker, const Common::UnitId targetId, const float range) const;

    // 쿨다운은 이미 썼다. isLastHit = 기술의 마지막 타격(넉백은 이때만).
    void Fire(Unit& attacker, const PendingCast& cast, const bool isLastHit, const Clock::time_point now);

    // 끝났으면(취소·마지막 타격) true, 아직 시전·동작 중이면 false. 쏜 타격 수(cast.nextHit)를 고친다.
    [[nodiscard]] bool TryResolveCast(PendingCast& cast, const Clock::time_point now);

    void CancelCast(Unit& caster, const PendingCast& cast);

    // 때가 된 타격을 쏜다. 마지막 타격까지 쐈으면 시전 중 표시를 풀고 true.
    [[nodiscard]] bool TryFireDueHits(Unit& caster, PendingCast& cast, const Clock::time_point now);

    // 첫 타격이 동작 시작보다 늦을 때만 둘레에 동작 시작을 알린다(0 이면 결과가 곧 간다).
    void NotifySwing(const PendingCast& cast) const;

    void RequeueCasts();

    void ResolveCasts(const Clock::time_point now);
    void ResolveHit(const PendingHit& hit, const Clock::time_point now);

    void OnKilled(const Unit& target, const Common::UnitId killer, const Common::SkillId skill,
                  const PendingHit::ERoute route, const bool isReflectKill, const Clock::time_point now);

    // reflectSkill·playerHp 는 그 플레이어 전투 칸에서 한 잠금으로 읽은 값이다(CombatComponent::GetReflectView).
    void ReflectKill(const Unit& player, Unit& monster, const PendingHit& hit, const Common::SkillId reflectSkill,
                     const int32_t playerHp, const Clock::time_point now);

    // 맞은 몬스터를 기술의 knockback 만큼 옮기고 옮긴 자리를 돌려준다(옮기지 않으면 hit.targetAt).
    [[nodiscard]] Common::Position KnockBack(Unit& target, const PendingHit& hit, const Clock::time_point now) const;

    void NotifySkill(const Common::UnitId caster, const Common::Z2CSkillNotify& notify) const;

    Zone& _zone;

    mutable std::mutex _pendingMutex;
    std::vector<PendingHit> _pendingHits;

    mutable std::mutex _castMutex;
    std::vector<PendingCast> _casts;
    // TICK 만. _casts 와 바꿔 들어 용량을 틱마다 다시 잡지 않는다
    std::vector<PendingCast> _resolvingCasts;

    IncomingStats _incoming;
    std::atomic<uint64_t> _castsStarted{};
    uint64_t _castsFired{};
    uint64_t _castsCanceled{};
    uint64_t _reflectKills{};
    uint64_t _dodgedHits{};
};
