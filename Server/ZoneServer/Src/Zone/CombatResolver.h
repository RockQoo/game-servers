#pragma once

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
    Common::ESkill skill{};
    int32_t damage{};
    std::chrono::steady_clock::time_point applyAt{};
    Common::Position attackerAt{};   // 사거리 판정에 쓴 위치(통지에 실려 클라이언트가 그린다)
    Common::Position targetAt{};
    ERoute route{ERoute::Local};
};

// 존 하나의 전투 2단계 처리기. 플레이어와 몬스터가 같은 길을 지난다.
//
//   1단계 Request  공격한 쪽의 주인 레인(플레이어 BASIC, 몬스터 TICK 병렬 틱). 공격자 생존 -> 대상(이 존, 자기 아님)
//                  -> 대상 생존 -> 사거리 -> 쿨다운 순으로 보고, 통과하면 적용 시각을 붙여 큐에 넣는다.
//                  쿨다운을 맨 뒤에 둬서 사거리 밖 같은 헛손질이 쿨다운을 태우지 않는다.
//   2단계 Resolve  존 틱(TICK, 유닛 병렬 틱이 끝난 뒤 하나의 스레드). 때가 된 것만 꺼내 대상을 다시 찾고, 아직
//                  살아 있으면 HP 를 깎고 대상 둘레에 알린다. 몬스터는 이때 때린 사람을 기억한다. 적용 때 공격자가
//                  죽어 있으면 버린다(지연 0인 지금은 같은 Resolve 의 앞선
//                  적중, 또는 판정과 적용 사이의 Resolve 로 죽은 경우).
//
// 경계 너머(Docs/zone-boundary-combat.html): 대상이 컨테이너에 없고 시야 격자에 고스트로 있으면 1단계는 고스트 위치로
// 사거리(+ Common::kGhostRangeSlack)와 쿨다운을 보고 Outgoing 으로 넣는다. 2단계는 그것을 깎지 않고 Zone::ForwardHit 로
// 넘겨 고스트 조각에 싣는다. 옆 존이 보낸 타격은 EnqueueIncoming 이 Incoming 으로 넣고 2단계가 같은 길로 깎는다.
//
// 큐는 여러 레인이 동시에 넣으므로 작은 뮤텍스로 지킨다. 꺼낼 때는 잠금 안에서 옮겨 담기만 하고, 적용은 잠금 밖에서 한다.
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

    // 1단계. 통과하면 예약한 적중을 돌려준다(아직 HP 는 깎이지 않았다). 거절 이유는 돌려주기만 한다 -- 알릴지는
    // 부른 쪽이 정한다.
    [[nodiscard]] std::expected<PendingHit, Common::EAttackReject>
    Request(Unit& attacker, const Common::UnitId targetId, const Common::ESkill skill, const Common::SkillSpec& spec,
            const Clock::time_point now);

    // 광역 1단계. 공격자가 살아 있고 쿨다운이 끝났으면 쿨다운을 **한 번만** 쓰고, targets 중 살아 있고 사거리 안인 것마다
    // 적중을 예약한다. 예약한 수(0 이면 쿨다운도 쓰지 않는다 -- 빈 곳에 헛휘두르지 않는다).
    int32_t RequestArea(Unit& attacker, std::span<const Common::UnitId> targets, const Common::ESkill skill,
                        const Common::SkillSpec& spec, const Clock::time_point now);

    // 2단계. **TICK 레인에서 유닛 틱이 끝난 뒤에만.** 적용 시각이 now 이하인 것을 처리한다.
    void Resolve(const Clock::time_point now);

    // **TICK 레인.** 옆 존이 판정해 보낸 타격(고스트 조각의 hits). 다음 Resolve 에서 깎는다.
    void EnqueueIncoming(const Common::GhostHit& hit);

    [[nodiscard]] size_t GetPendingCount() const;

    // 옆 존이 보낸 타격 중 깎은 수, 대상이 없거나 존 이동 중이라 버린 수(결정 ③). TICK 레인만 쓴다. 꺼내면 0 으로.
    struct IncomingStats
    {
        uint64_t applied{};
        uint64_t dropped{};
    };
    [[nodiscard]] IncomingStats GetIncomingStats() const noexcept { return _incoming; }
    IncomingStats TakeIncomingStats() noexcept { return std::exchange(_incoming, {}); }

private:
    // 대상이 컨테이너에 없을 때. 시야 격자의 고스트면 고스트 위치로 판정해 Outgoing 으로 넣는다.
    [[nodiscard]] std::expected<PendingHit, Common::EAttackReject>
    RequestGhost(Unit& attacker, const Common::UnitId targetId, const Common::ESkill skill, const Common::SkillSpec& spec,
                 const Clock::time_point now);

    Zone& _zone;

    mutable std::mutex _pendingMutex;
    std::vector<PendingHit> _pending;

    IncomingStats _incoming;
};
