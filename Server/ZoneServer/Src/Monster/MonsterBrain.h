#pragma once

#include "Monster/BehaviorTree.h"

#include "Server/Common/Src/Combat.h"
#include "Server/Common/Src/Ids.h"
#include "Server/Common/Src/Packet/ZonePackets.h"

// 몬스터 한 종류의 수치. 지금은 한 종류뿐이다.
struct MonsterSpec
{
    int32_t maxHp{60};
    float aggroRadius{12.0f};   // 이 안에 들어온 플레이어를 쫓기 시작한다
    float leashRadius{35.0f};   // 처음 자리에서 이만큼 멀어지면 포기하고 돌아간다
    float speed{18.0f};         // 단위/초. 플레이어(30)보다 느려서 도망칠 수 있다
    Common::SkillSpec bite{5.0f, 1500, 8};
    std::chrono::milliseconds respawnDelay{5000};
};

inline constexpr MonsterSpec kMonsterSpec{};

// 몬스터가 세계에 묻고 시키는 것. 두뇌(MonsterBrain)는 이것만 안다 -- 존·격자·패킷을 모르므로
// 가짜 세계로 단위 테스트한다. 실제 구현은 Monster.cpp 의 존 어댑터다.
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

    // HP 를 채우고 처음 자리에 다시 세운다.
    virtual void Respawn(const Common::Position home) = 0;
};

// 이번 틱에 두뇌가 무엇을 했나. 로그와 테스트가 본다.
enum class EMonsterActivity : uint8_t
{
    Idle,
    Chase,
    Attack,
    Return,
    Dead,
};

// 몬스터 한 마리의 판단. 행동 트리(BehaviorTree.h)를 틱마다 뿌리부터 평가한다:
//
//   Selector
//   ├─ Sequence: 죽었나 -> (부활 시간이면 부활, 아니면 대기)
//   ├─ Sequence: 대상 유지·획득 -> 줄(leash) 안인가 -> (사거리면 공격, 아니면 추격)
//   ├─ Sequence: 집에서 떨어졌나 -> 집으로
//   └─ 대기
//
// 줄이 끊기면 대상을 버리고 **집에 닿을 때까지 어그로를 받지 않는다**(줄 끝에서 쫓았다 돌아갔다를 반복하지 않게).
//
// **TICK 레인의 병렬 틱에서, 그 몬스터 하나만 부른다.** 어그로(맞았을 때 때린 사람)만 다른 레인이 쓰므로 원자 변수다.
class MonsterBrain final
{
public:
    MonsterBrain(const Common::Position home, const MonsterSpec& spec) noexcept
        : _home(home)
        , _spec(spec)
    {
    }

    struct Senses
    {
        Common::Position self{};
        bool dead{};
        bool canRevive{};
        float deltaSeconds{};
    };

    EMonsterActivity Tick(IMonsterWorld& world, const Senses& senses);

    // 맞았다. 때린 레인에서 불린다. 다음 틱에 대상이 없으면 이 사람을 쫓는다.
    void OnAttacked(const Common::UnitId attacker) noexcept { _aggro.store(attacker, std::memory_order_release); }

    [[nodiscard]] Common::Position GetHome() const noexcept { return _home; }
    [[nodiscard]] Common::UnitId GetTarget() const noexcept { return _target; }
    [[nodiscard]] const MonsterSpec& GetSpec() const noexcept { return _spec; }

private:
    struct Context;
    static const Bt::Node<Context>& Tree();

    const Common::Position _home;
    const MonsterSpec _spec;

    Common::UnitId _target{};
    bool _returning{false};
    std::atomic<Common::UnitId> _aggro{};
};
