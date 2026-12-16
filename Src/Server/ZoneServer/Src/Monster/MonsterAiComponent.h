#pragma once

#include "Server/Core/Src/Ai/BehaviorTree.h"
#include "Unit/UnitComponent.h"

#include "Server/Common/Gen/Monster.h"
#include "Server/Common/Src/Combat.h"
#include "Server/Common/Gen/Item.h"
#include "Server/Common/Src/Ids.h"
#include "Server/Common/Src/ItemInfo.h"
#include "Server/Common/Src/Packet/ZonePackets.h"

// monsters.csv 한 줄(MonsterRow)로 Data/MonsterTable.cpp 가 만든다. 아래 기본값은 테이블 없이 세우는 테스트용이다.
struct MonsterSpec
{
    // GetGameData().Get<MonsterSpec>(id)
    using Key = Common::MonsterTemplateId;

    // 출현 통지의 variant(클라이언트가 같은 csv 로 모델을 고른다)
    Common::MonsterTemplateId templateId{1};
    int32_t maxHp{60};
    float aggroRadius{12.0f};
    // 처음 자리에서 이만큼 멀어지면 포기하고 돌아간다
    float leashRadius{35.0f};
    // 플레이어(30)보다 느려서 도망칠 수 있다
    float speed{18.0f};
    // 통지의 기술 번호는 Common::kMonsterAttackSkill
    Common::SkillSpec bite{5.0f, 1500, 8};
    // boss 만 쓴다(기본 공격과 쿨다운 칸이 따로). 기본값은 skills.csv boss_slam 과 같은 수치에 시전 없음. id 0 = 없음.
    Common::SkillSpec areaSkill{.range = 0.0f, .cooldownMs = 6000, .damage = 25, .id = Common::SkillId{20},
                                .shape = Common::ESkillShape::Circle, .origin = Common::ESkillOrigin::Self,
                                .size = 8.0f};
    int32_t dropGold{6};
    // items.csv id(털가죽). dropChance 확률로 떨어뜨린다(kNoItem 이면 없음)
    Common::ItemTemplateId dropItem{2};
    // Random 이면 dropItem 대신 재료 중 무작위
    EDropPick dropPick{EDropPick::Item};
    // %
    int32_t dropChance{30};
    EMonsterAi ai{EMonsterAi::Melee};
    int32_t exp{};
};

inline constexpr MonsterSpec kMonsterSpec{};

// 판단(MonsterAiComponent::Tick)은 이것만 알아 가짜 세계로 단위 테스트한다. 실제 구현은 MonsterAiComponent.cpp 의 존 어댑터다.
class IMonsterWorld
{
public:
    virtual ~IMonsterWorld() = default;

    struct TargetView
    {
        Common::Position position{};
        bool isAlive{};
    };

    [[nodiscard]] virtual std::optional<TargetView> FindTarget(const Common::UnitId target) const = 0;

    [[nodiscard]] virtual std::optional<Common::UnitId> FindNearestPlayer(const Common::Position from,
                                                                        const float radius) const = 0;

    // 사거리·쿨다운 판정은 존이 한다.
    virtual bool TryAttack(const Common::UnitId target, const Common::SkillId skill, const Common::SkillSpec& spec) = 0;

    // 광역 대상을 찾기 전에 본다: 쿨다운 중에 틱마다 둘레 목록을 새로 만들지 않게.
    [[nodiscard]] virtual bool IsSkillReady(const Common::SkillSpec& spec) const = 0;

    // 둘레의 산 플레이어 수를 돌려주고 0 이면 쓰지 않는다(빈 곳에 헛휘두르지 않는다). 시전이 있으면 끝날 때 그때 둘레가 맞는다.
    virtual int32_t AttackArea(const Common::SkillSpec& spec) = 0;

    // 바로 적용하지 않는다: 남의 AI 칸을 틱 안에서 잠그면 서로 부르는 두 마리가 교착한다.
    // 존이 모아 두었다가 Resolve 뒤 한 스레드에서 넣는다(Zone::ApplyAssists).
    virtual void CallForHelp(const Common::UnitId target, const float radius) = 0;

    virtual void MoveTo(const Common::Position position) = 0;
};

enum class EMonsterActivity : uint8_t
{
    Idle,
    Chase,
    Attack,
    Return,
    Dead,
    // coward
    Flee,
    // patrol
    Patrol,
    // boss: 광역 공격(시전 중 포함)
    Slam,
    // 밀리거나 끌려간 직후 잠깐 선다(skills.csv knockback)
    Knocked,
};

// 행동 트리 뼈대(죽음 -> 대상·줄 안 -> 싸움 -> 쉴 때)는 모든 방식이 같고 싸움·쉴 때 가지만 방식마다 다르다(TreeFor, dummy 만 늘 제자리).
// 줄이 끊기면 집에 닿을 때까지 어그로를 받지 않는다: 줄 끝에서 쫓았다 돌아갔다를 반복하지 않게.
// 틱이 Write 인 것은 의도된 설계다: 이 칸의 쓰기 잠금을 쥔 채 공격·이동이 자기 다른 칸(전투·이동)과 대상의 칸을 잠근다.
// 그래서 남의 AI 칸은 틱 안에서 잠그지 않는다(어그로는 Resolve, 동료 부름은 ApplyAssists 가 틱 뒤 한 스레드에서 넣는다).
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

    void OnTick(Unit& owner, const UnitTickContext& context);

    struct Senses
    {
        Common::Position self{};
        bool isDead{};
        float deltaSeconds{};
        float hpRatio{1.0f};
        // 움직이면 시전이 취소되므로 서서 기다린다
        bool isCasting{};
    };

    EMonsterActivity Tick(IMonsterWorld& world, const Senses& senses);

    // 다음 틱에 대상이 없으면 이 사람을 쫓는다.
    void OnAttacked(const Common::UnitId attacker) noexcept { _aggro = attacker; }

    // 밀린 자리에서 바로 다시 걸어 들어오면 밀림이 보이지 않는다.
    void OnKnockedBack(const float seconds) noexcept { _knockedLeft = std::max(_knockedLeft, seconds); }

    // 맞은 사람·대상이 없고 귀환 중도 아닐 때만 받는다: 같은 틱에 맞았으면 때린 사람이 먼저고, 싸우는 몬스터가 묵은 부름을
    // 들고 있다가 나중에 엉뚱한 대상을 쫓지 않게.
    void OnCalledForHelp(const Common::UnitId target) noexcept
    {
        if (!_aggro.IsValid() && !_target.IsValid() && !_isReturning)
        {
            _called = target;
        }
    }

    [[nodiscard]] Common::UnitId GetTarget() const noexcept { return _target; }
    [[nodiscard]] const MonsterSpec& GetSpec() const noexcept { return _spec; }
    [[nodiscard]] EMonsterActivity GetLastActivity() const noexcept { return _lastActivity; }
    [[nodiscard]] bool IsEnraged() const noexcept { return _isEnraged; }

private:
    struct Context
    {
        MonsterAiComponent& ai;
        IMonsterWorld& world;
        const Senses& senses;
        EMonsterActivity activity{EMonsterActivity::Idle};
        IMonsterWorld::TargetView target{};

        [[nodiscard]] float MaxStep() const noexcept { return ai._spec.speed * senses.deltaSeconds; }
    };
    using Node = Core::BtNode<Context>;

    struct LifeNodes
    {
        Node isDead;
        Node stayDead;
        Node keepOrFindTarget;
        Node withinLeash;
    };
    struct AttackNodes
    {
        Node meleeFight;
        Node rangedFight;
    };
    struct RestNodes
    {
        Node homeThenIdle;
        Node homeThenPatrol;
        Node stand;
    };
    using Trees = std::array<Node, Common::kEMonsterAiValues.size()>;

    static const Core::BtNode<Context>& TreeFor(const EMonsterAi ai);
    static Trees MakeTrees();
    static LifeNodes MakeLifeNodes();
    static Node MakeKeepOrFindTarget();
    static AttackNodes MakeAttackNodes();
    static Node MakeCowardFight(const Node& meleeFight);
    static Node MakeBossFight(const Node& meleeFight);
    static RestNodes MakeRestNodes();

    const Common::Position _home;
    const MonsterSpec _spec;

    Common::UnitId _target{};
    bool _isReturning{false};
    Common::UnitId _aggro{};
    Common::UnitId _called{};
    EMonsterActivity _lastActivity{EMonsterActivity::Idle};
    // 초
    float _knockedLeft{};

    // 방식별 상태. 쓰지 않는 방식이면 그대로 둔다.
    // coward: 초
    float _fleeLeft{};
    // coward: 한 생에 한 번만
    bool _hasFled{false};
    // patrol
    size_t _waypoint{};
    // boss: 들어가면 죽을 때까지
    bool _isEnraged{false};
};
