#pragma once

#include "Monster/BehaviorTree.h"
#include "Unit/UnitComponent.h"

#include "Server/Common/Src/Combat.h"
#include "Server/Common/Src/Ids.h"
#include "Server/Common/Src/Packet/ZonePackets.h"

// 몬스터 한 종류의 수치. 종류(Common::EMonsterKind)마다 하나씩이다(MonsterSpecOf).
struct MonsterSpec
{
    Common::EMonsterKind kind{Common::EMonsterKind::Cat};
    int32_t maxHp{60};
    float aggroRadius{12.0f};   // 이 안에 들어온 플레이어를 쫓기 시작한다
    float leashRadius{35.0f};   // 처음 자리에서 이만큼 멀어지면 포기하고 돌아간다
    float speed{18.0f};         // 단위/초. 플레이어(30)보다 느려서 도망칠 수 있다
    Common::SkillSpec bite{5.0f, 1500, 8};
};

// 약·중·강. 고양이가 기본(테스트가 쓰는 kMonsterSpec)이다.
inline constexpr std::array kMonsterSpecs{
    MonsterSpec{Common::EMonsterKind::Chicken, 40, 8.0f, 25.0f, 20.0f, Common::SkillSpec{4.0f, 1200, 4}},
    MonsterSpec{Common::EMonsterKind::Cat, 60, 12.0f, 35.0f, 18.0f, Common::SkillSpec{5.0f, 1500, 8}},
    MonsterSpec{Common::EMonsterKind::Bear, 120, 14.0f, 40.0f, 14.0f, Common::SkillSpec{6.0f, 2000, 15}},
};

[[nodiscard]] constexpr const MonsterSpec& MonsterSpecOf(const Common::EMonsterKind kind) noexcept
{
    return kMonsterSpecs[std::to_underlying(kind) % kMonsterSpecs.size()];
}

static_assert(kMonsterSpecs.size() == Common::kMonsterKindCount);
static_assert(MonsterSpecOf(Common::EMonsterKind::Bear).kind == Common::EMonsterKind::Bear);

inline constexpr MonsterSpec kMonsterSpec = MonsterSpecOf(Common::EMonsterKind::Cat);

// 몬스터가 세계에 묻고 시키는 것. 판단(MonsterAiComponent::Tick)은 이것만 안다 -- 존·격자·패킷을 모르므로
// 가짜 세계로 단위 테스트한다. 실제 구현은 MonsterAiComponent.cpp 의 존 어댑터다.
class IMonsterWorld
{
public:
    virtual ~IMonsterWorld() = default;

    struct TargetView
    {
        Common::Position position{};
        bool alive{};
    };

    // 대상이 아직 이 존에 있으면 위치와 생존. 떠났으면 nullopt.
    [[nodiscard]] virtual std::optional<TargetView> FindTarget(const Common::UnitId target) const = 0;

    // from 에서 radius 안의 가장 가까운 산 플레이어.
    [[nodiscard]] virtual std::optional<Common::UnitId> FindNearestPlayer(const Common::Position from,
                                                                        const float radius) const = 0;

    // 공격을 시도한다(사거리·쿨다운 판정은 존이 한다). 맞혔으면 true.
    virtual bool Attack(const Common::UnitId target) = 0;

    virtual void MoveTo(const Common::Position position) = 0;
};

// 이번 틱에 AI 가 무엇을 했나. 로그와 테스트가 본다.
enum class EMonsterActivity : uint8_t
{
    Idle,
    Chase,
    Attack,
    Return,
    Dead,
};

// 몬스터 한 마리의 AI 컴포넌트. 행동 트리(BehaviorTree.h)를 틱마다 뿌리부터 평가한다:
//
//   Selector
//   ├─ 죽었나 -> 가만히(시체는 MonsterSpawner 가 치우고 새 몬스터를 세운다)
//   ├─ Sequence: 대상 유지·획득 -> 줄(leash) 안인가 -> (사거리면 공격, 아니면 추격)
//   ├─ Sequence: 집에서 떨어졌나 -> 집으로
//   └─ 대기
//
// 줄이 끊기면 대상을 버리고 **집에 닿을 때까지 어그로를 받지 않는다**(줄 끝에서 쫓았다 돌아갔다를 반복하지 않게).
//
// 틱은 Write 다 -- 틀이 이 칸의 쓰기 잠금을 쥔 채 OnTick 을 부른다. 그 안에서 공격·이동은 자기 다른 칸(전투·이동)과
// 대상의 칸을 다시 잠근다. 어그로는 전투 2단계(CombatResolver::Resolve)가 이 칸의 쓰기 잠금으로 넣는다.
class MonsterAiComponent final
{
public:
    static constexpr EUnitComponent kSlot = EUnitComponent::MonsterAi;
    static constexpr ETickMode kTickMode = ETickMode::Write;

    MonsterAiComponent(const Common::Position home, const MonsterSpec& spec) noexcept
        : _home(home)
        , _spec(spec)
    {
    }

    // 존 위에서 한 틱. 이번 틱의 세계(존 어댑터)와 감각을 만들어 Tick 을 부른다.
    void OnTick(Unit& owner, const UnitTickContext& context);

    struct Senses
    {
        Common::Position self{};
        bool dead{};
        float deltaSeconds{};
    };

    // 판단만. 존을 모르므로 가짜 세계로 테스트한다.
    EMonsterActivity Tick(IMonsterWorld& world, const Senses& senses);

    // 맞았다. 다음 틱에 대상이 없으면 이 사람을 쫓는다.
    void OnAttacked(const Common::UnitId attacker) noexcept { _aggro = attacker; }

    [[nodiscard]] Common::Position GetHome() const noexcept { return _home; }
    [[nodiscard]] Common::UnitId GetTarget() const noexcept { return _target; }
    [[nodiscard]] const MonsterSpec& GetSpec() const noexcept { return _spec; }
    [[nodiscard]] EMonsterActivity GetLastActivity() const noexcept { return _lastActivity; }

private:
    struct Context;
    static const Bt::Node<Context>& Tree();

    const Common::Position _home;
    const MonsterSpec _spec;

    Common::UnitId _target{};
    bool _returning{false};
    Common::UnitId _aggro{};
    EMonsterActivity _lastActivity{EMonsterActivity::Idle};
};
