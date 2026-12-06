#pragma once

#include "Monster/BehaviorTree.h"
#include "Unit/UnitComponent.h"

#include "Server/Common/Src/Combat.h"
#include "Server/Common/Src/CurrencyType.h"
#include "Server/Common/Src/Ids.h"
#include "Server/Common/Src/Packet/ZonePackets.h"

// 몬스터 행동 방식. monsters.csv 의 ai 열이고, 방식마다 행동 트리가 하나다(MonsterAiComponent::TreeFor).
enum class EMonsterAi : uint8_t
{
    Melee,    // 쫓아가 근접 공격
    Ranged,   // 사거리 끝에서 쏘고, 너무 붙으면 물러난다
    Coward,   // HP 가 낮아지면 잠깐 도망쳤다가 돌아와 싸운다
    Pack,     // 대상을 잡으면 주변 같은 종류를 부른다
    Patrol,   // 집 둘레를 돌다가 발견하면 쫓는다
    Boss,     // HP 절반 아래서 광폭화(빠르고 세게) + 주기적인 광역 공격
    Dummy,    // 테스트 몹: 서 있기만 한다(쫓지도 때리지도 않는다). 죽지 않는다 -- HP 가 바닥나면 다시 찬다(Monster 생성자)
};

// 몬스터 한 종류의 수치. 데이터 테이블 Data/monsters.csv 한 줄이다(Data/MonsterTable).
struct MonsterSpec
{
    using Key = Common::MonsterTemplateId;   // GetGameData().Get<MonsterSpec>(id)

    Common::MonsterTemplateId templateId{1};   // 출현 통지의 variant 로 클라이언트에 간다(같은 csv 로 모델을 고른다)
    int32_t maxHp{60};
    float aggroRadius{12.0f};   // 이 안에 들어온 플레이어를 쫓기 시작한다
    float leashRadius{35.0f};   // 처음 자리에서 이만큼 멀어지면 포기하고 돌아간다
    float speed{18.0f};         // 단위/초. 플레이어(30)보다 느려서 도망칠 수 있다
    Common::SkillSpec bite{5.0f, 1500, 8};   // 기본 공격(통지의 기술 번호는 Common::kMonsterAttackSkill)
    // 광역 기술(skills.csv 한 줄, monsters.csv 의 area_skill). boss 만 쓴다 -- 광폭화한 뒤 시전한다. 기본 공격과 쿨다운 칸이 따로다.
    // 테이블 없이 세우는 테스트는 아래 기본값(skills.csv 의 boss_slam 과 같은 수치, 시전 없음)이다. id 가 0 이면 없음.
    Common::SkillSpec areaSkill{.range = 0.0f, .cooldownMs = 6000, .damage = 25, .id = Common::SkillId{20},
                                .shape = Common::ESkillShape::Circle, .origin = Common::ESkillOrigin::Self, .size = 8.0f};
    int32_t dropGold{6};                    // 죽으면 늘 떨어뜨리는 골드
    EItemType dropItem{EItemType::Fur};     // 확률로 같이 떨어뜨리는 아이템(None 이면 없음)
    EMonsterAi ai{EMonsterAi::Melee};
    int32_t exp{};                          // 처치한 플레이어가 받는 경험치(monsters.csv exp, Docs/levels.html). 0 이면 주지 않는다
};

// 테이블 없이 몬스터 하나를 세우는 테스트의 기본값.
inline constexpr MonsterSpec kMonsterSpec{};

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

    // 공격을 시도한다(사거리·쿨다운 판정은 존이 한다). 판정을 통과했으면 true.
    virtual bool Attack(const Common::UnitId target, const Common::SkillId skill, const Common::SkillSpec& spec) = 0;

    // 그 기술을 지금 쓸 수 있나(시전 중이 아니고 쿨다운이 끝났나). 광역 대상을 찾기 **전에** 본다 -- 쿨다운 중에 틱마다
    // 둘레 목록을 새로 만들지 않게(리뷰 C1-08, 사용자 결정 #10).
    [[nodiscard]] virtual bool IsSkillReady(const Common::SkillSpec& spec) const = 0;

    // 나를 중심으로 한 광역 기술(skills.csv circle+self, spec.size 반지름). 둘레에 산 플레이어가 있으면 기술을 쓰기 시작한다 --
    // 시전이 있으면 시전 시작(끝날 때 그때 둘레에 있는 사람이 맞는다), 없으면 바로 판정. 쿨다운은 한 번만 쓴다. 쓰기 시작할 때 둘레의
    // 산 플레이어 수(0 이면 쓰지 않았다 -- 빈 곳에 헛휘두르지 않는다).
    virtual int32_t AttackArea(const Common::SkillSpec& spec) = 0;

    // radius 안의 같은 종류 몬스터에게 target 을 같이 치자고 부른다. **바로 적용하지 않는다** -- 남의 AI 칸을 틱 안에서
    // 잠그면 서로 부르는 두 마리가 교착하므로, 존이 모아 두었다가 틱이 끝난 뒤 한 스레드에서 넣는다(Zone::ApplyAssists).
    virtual void CallForHelp(const Common::UnitId target, const float radius) = 0;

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
    Flee,      // coward: 도망
    Patrol,    // patrol: 순찰
    Slam,      // boss: 광역 공격(시전 중 포함)
};

// 몬스터 한 마리의 AI 컴포넌트. 행동 트리(BehaviorTree.h)를 틱마다 뿌리부터 평가한다. 뼈대는 모든 방식이 같고
// "싸움"과 "쉴 때" 가지만 방식(EMonsterAi)마다 다르다:
//
//   Selector
//   ├─ 죽었나 -> 가만히(시체는 MonsterSpawner 가 치우고 새 몬스터를 세운다)
//   ├─ Sequence: 대상 유지·획득(pack 은 새 대상이면 동료를 부른다) -> 줄(leash) 안인가 -> 싸움
//   │     melee·pack·patrol: 사거리면 공격, 아니면 추격
//   │     ranged: 너무 붙으면 물러나며 쏘기 > 사거리면 쏘기 > 추격
//   │     coward: HP 30% 이하면 한 번 3초 도망(줄 안에서) > melee
//   │     boss:   시전 중이면 제자리 > HP 50% 이하면 광폭화 -> (쿨다운이 끝났으면) 광역 기술 > melee(광폭화 수치)
//   └─ 쉴 때: patrol 은 집 둘레 순찰, 나머지는 집으로 -> 대기
//
// dummy(테스트 몹)만 뼈대가 다르다: 죽었나 -> 가만히, 아니면 늘 제자리 대기(대상·어그로·부름을 버린다).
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
        float hpRatio{1.0f};    // 지금 HP / 최대 HP. coward·boss 가 본다
        bool casting{};         // 기술을 시전하는 중이다(boss 광역). 움직이면 취소되므로 서서 기다린다
    };

    // 판단만. 존을 모르므로 가짜 세계로 테스트한다.
    EMonsterActivity Tick(IMonsterWorld& world, const Senses& senses);

    // 맞았다. 다음 틱에 대상이 없으면 이 사람을 쫓는다.
    void OnAttacked(const Common::UnitId attacker) noexcept { _aggro = attacker; }

    // pack 동료가 같이 치자고 불렀다. 맞은 사람·쫓는 대상이 없고 집으로 돌아가는 중도 아닐 때만 받는다 -- 같은 틱에 맞았으면
    // 때린 사람이 먼저고, 이미 싸우는 몬스터가 묵은 부름을 들고 있다가 나중에 엉뚱한 대상을 쫓지 않게. 부름으로 잡은 대상은
    // 다시 부르지 않는다(한 단계만).
    void OnCalledForHelp(const Common::UnitId target) noexcept
    {
        if (!_aggro.IsValid() && !_target.IsValid() && !_returning)
        {
            _called = target;
        }
    }

    [[nodiscard]] Common::Position GetHome() const noexcept { return _home; }
    [[nodiscard]] Common::UnitId GetTarget() const noexcept { return _target; }
    [[nodiscard]] const MonsterSpec& GetSpec() const noexcept { return _spec; }
    [[nodiscard]] EMonsterActivity GetLastActivity() const noexcept { return _lastActivity; }
    [[nodiscard]] bool IsEnraged() const noexcept { return _enraged; }

private:
    struct Context;
    static const Bt::Node<Context>& TreeFor(const EMonsterAi ai);

    const Common::Position _home;
    const MonsterSpec _spec;

    Common::UnitId _target{};
    bool _returning{false};
    Common::UnitId _aggro{};
    Common::UnitId _called{};   // 동료의 부름(OnCalledForHelp)
    EMonsterActivity _lastActivity{EMonsterActivity::Idle};

    // 방식별 상태. 쓰지 않는 방식이면 그대로 둔다.
    float _fleeLeft{};          // coward: 남은 도망 시간(초)
    bool _fled{false};          // coward: 이번 생에 이미 도망쳤나(한 번만)
    size_t _waypoint{};         // patrol: 다음에 갈 꼭짓점
    bool _enraged{false};       // boss: 광폭화(한 번 들어가면 죽을 때까지)
};
