#pragma once

#include "Player/PlayerContext.h"
#include "Unit/UnitComponent.h"

#include "Server/Common/Src/Combat.h"
#include "Server/Common/Src/Packet/ClientPackets.h"

// 유닛 하나의 HP 와 기술 쿨다운·시전 상태. 플레이어와 몬스터가 같은 것을 쓴다.
//
// **전투는 두 단계다**(CombatResolver.h):
//   1단계 판정  공격한 쪽의 주인 레인(플레이어 BASIC, 몬스터 TICK) -- 생존·사거리를 보고 자기 쿨다운을 쓴다
//   2단계 적용  존 틱(TICK, 유닛 병렬 틱이 끝난 뒤 하나의 스레드) -- 여기서만 HP 를 깎는다
// HP 를 쓰는 곳이 2단계 하나라서 원자 연산 없이 이 컴포넌트의 잠금으로 지킨다.
//
// 틱은 Self 다 -- 부활할 때가 된 유닛은 드물어서 읽기 잠금으로 먼저 거르고, 부활 통지는 쓰기 잠금을 놓은 뒤에 한다.
class CombatComponent final
{
public:
    using Clock = std::chrono::steady_clock;

    static constexpr EUnitComponent kSlot = EUnitComponent::Combat;
    static constexpr ETickMode kTickMode = ETickMode::Self;

    // autoReviveDelay: 죽은 뒤 이만큼 지나면 그 자리에서 스스로 일어난다(플레이어). 없으면 스스로 일어나지 않는다 --
    // 몬스터는 AI 가 처음 자리로 데려가 일으킨다.
    // immortal: HP 가 바닥나면 쓰러지지 않고 다시 가득 찬다(테스트 몹).
    // level: 둘레에 보이는 레벨(출현 통지의 level). 플레이어만 1 이상, 몬스터는 0(그리지 않는다).
    CombatComponent(const int32_t maxHp, const std::optional<std::chrono::milliseconds> autoReviveDelay,
                    const bool immortal = false, const uint8_t level = 0) noexcept
        : _maxHp(maxHp)
        , _hp(maxHp)
        , _autoReviveDelay(autoReviveDelay)
        , _immortal(immortal)
        , _level(level)
    {
    }

    // 이 컴포넌트가 받는 클라이언트 패킷을 표에 올린다. 기동 때 한 번.
    static void RegisterHandlers(PlayerPacketDispatcher& packetDispatcher);

    static void Tick(Core::RwLocked<CombatComponent>& self, Unit& owner, const UnitTickContext& context);

    [[nodiscard]] int32_t GetHp() const noexcept { return _hp; }
    [[nodiscard]] bool IsDead() const noexcept { return _hp <= 0; }

    // HP 를 같은 시점 값으로 한 번에(밖에서 combat->GetHpView() 하면 잠금 한 번). 값을 여러 개 읽으려고 -> 를 여러 번 쓰지 않는다.
    struct HpView
    {
        int32_t hp{};
        int32_t maxHp{};

        [[nodiscard]] bool IsDead() const noexcept { return hp <= 0; }
        [[nodiscard]] float Ratio() const noexcept { return maxHp > 0 ? static_cast<float>(hp) / static_cast<float>(maxHp) : 0.0f; }
    };
    [[nodiscard]] HpView GetHpView() const noexcept { return HpView{.hp = _hp, .maxHp = _maxHp}; }

    // 출현 통지에 싣는 값(HP 와 레벨)을 같은 시점에(Unit::Describe 가 한 번 읽는다).
    struct AppearView
    {
        HpView hp;
        uint8_t level{};
    };
    [[nodiscard]] AppearView GetAppearView() const noexcept { return AppearView{GetHpView(), _level}; }

    // 레벨이 바뀌었다(Docs/levels.html). 레벨·최대 HP 를 바꾸고 바꾼 뒤 HP 를 돌려준다. **현재 HP 규칙**:
    //   레벨 업(healToFull)  살아 있으면 새 최대 HP 로 가득 채운다(보상). 쓰러져 있으면 0 그대로 -- 부활(TryAutoRevive)하면 새 최대로 찬다
    //   되돌리기(롤백)        HP 는 그대로 두고 새 최대 HP 를 넘으면 자른다(가득 채운 것은 되돌리지 않는다 -- 이전 HP 를 들고 있지 않다)
    // 플레이어 BASIC(처치 경험치 지급)이 한 줄로 부른다. 확인과 변경이 한 잠금 안이다.
    HpView ApplyLevel(const uint8_t level, const int32_t maxHp, const bool healToFull) noexcept
    {
        _level = level;
        _maxHp = std::max(maxHp, 1);
        if (!IsDead())
        {
            _hp = healToFull ? _maxHp : std::min(_hp, _maxHp);
        }
        return GetHpView();
    }

    // HP 와 시전 중인가를 같은 시점에(몬스터 AI 가 틱마다 한 번 읽는다).
    struct StateView
    {
        HpView hp;
        bool casting{};
    };
    [[nodiscard]] StateView GetStateView() const noexcept { return StateView{GetHpView(), _castSkill.IsValid()}; }

    struct Hit
    {
        int32_t damage{};
        int32_t hpAfter{};
        bool killed{};
    };

    // 이미 죽어 있으면 nullopt. 남은 HP 보다 큰 피해는 남은 만큼만 깎는다(통지의 damage 가 실제 깎인 양).
    [[nodiscard]] std::optional<Hit> TakeDamage(const int32_t damage, const Clock::time_point now) noexcept
    {
        if (IsDead())
        {
            return std::nullopt;
        }

        const int32_t before = _hp;
        _hp = std::max(_hp - std::max(damage, 0), 0);
        if (_hp == 0 && _immortal)
        {
            _hp = _maxHp;   // 쓰러지지 않고 다시 찬다. 깎인 양은 그대로 알린다
            return Hit{before, _hp, false};
        }
        if (_hp == 0)
        {
            _diedAt = now;   // 부활 시각의 기준
        }
        return Hit{before - _hp, _hp, _hp == 0};
    }

    // 죽은 지 respawnDelay 가 지났나. 살아 있으면 false.
    [[nodiscard]] bool CanRevive(const Clock::time_point now, const std::chrono::milliseconds respawnDelay) const noexcept
    {
        return IsDead() && now - _diedAt >= respawnDelay;
    }

    // 스스로 일어날 때가 됐으면 일으키고 일어난 뒤 HP. 아니면 nullopt. 확인과 부활이 같은 잠금 안이다(Tick).
    [[nodiscard]] std::optional<int32_t> TryAutoRevive(const Clock::time_point now) noexcept
    {
        if (!ShouldAutoRevive(now))
        {
            return std::nullopt;
        }
        Revive();
        return _hp;
    }

    // 마지막으로 죽은 시각. 살아 있으면 의미 없다(시체를 언제 치울지 정하는 데 쓴다).
    [[nodiscard]] Clock::time_point GetDiedAt() const noexcept { return _diedAt; }

    // 쿨다운이 끝났으면 지금부터 다시 세고 true. 1단계(판정)에서 공격한 쪽이 부른다(시전 없는 기술: 몬스터 기본 공격·광역).
    [[nodiscard]] bool TryUseSkill(const Common::SkillId skill, const Clock::time_point now,
                                   const std::chrono::milliseconds cooldown) noexcept
    {
        auto& readyAt = _readyAt[skill];
        if (now < readyAt)
        {
            return false;
        }
        readyAt = now + cooldown;
        return true;
    }

    // 시전 중이 아니고 쿨다운이 끝났나. 몬스터 AI 가 광역을 쓰기 전에 먼저 본다(대상 찾기를 하기 전에, 리뷰 C1-08).
    [[nodiscard]] bool IsSkillReady(const Common::SkillId skill, const Clock::time_point now) const noexcept
    {
        const auto found = _readyAt.find(skill);
        return !_castSkill.IsValid() && (found == _readyAt.end() || now >= found->second);
    }

    // 기술을 쓰기 시작한다: 시전 중이면 Casting, 쿨다운이면 Cooldown. 통과하면 쿨다운을 지금부터 세고, 시전이 있는 범위 기술이면 시전
    // 중으로 표시한다(끝나거나 취소되면 CombatResolver 가 EndCast). 확인과 표시가 한 잠금 안이다. 한 대상 기술은 시전 길이 없어(바로
    // 판정, EndCast 를 부를 곳이 없다) castMs 가 있어도 표시하지 않는다 -- ValidateSkill(Data/SkillTable) 을 거치지 않은 SkillSpec 이 들어와도
    // 시전 중 표시가 영영 남지 않게(리뷰 C1-03).
    [[nodiscard]] std::expected<void, Common::EAttackReject> TryBeginSkill(const Common::SkillId skill, const Common::SkillSpec& spec,
                                                                          const Clock::time_point now) noexcept
    {
        if (_castSkill.IsValid())
        {
            return std::unexpected(Common::EAttackReject::Casting);
        }
        if (!TryUseSkill(skill, now, std::chrono::milliseconds{spec.cooldownMs}))
        {
            return std::unexpected(Common::EAttackReject::Cooldown);
        }
        if (spec.castMs > 0 && spec.IsArea())
        {
            _castSkill = skill;
        }
        return {};
    }

    // 자기 효과 기술(Self, skills.csv effect)을 켠다: 쓰러져 있으면 AttackerDead, 시전 중이면 Casting, 쿨다운이면 Cooldown. 통과하면 쿨다운을
    // 지금부터 세고 효과를 now + durationMs 까지 켠다(이미 켜져 있으면 더 늦은 쪽). 생존 확인과 켜기가 한 잠금 안이다 -- 밖에서 IsDead() 를
    // 따로 보면 그 사이에 쓰러진 채 켜지고 쿨다운을 쓴다(리뷰 C1-03).
    [[nodiscard]] std::expected<void, Common::EAttackReject> TryBeginSelfEffect(const Common::SkillSpec& spec,
                                                                               const Clock::time_point now) noexcept
    {
        if (IsDead())
        {
            return std::unexpected(Common::EAttackReject::AttackerDead);
        }
        if (const auto begun = TryBeginSkill(spec.id, spec, now); !begun)
        {
            return begun;
        }
        if (spec.effect == Common::ESkillEffect::ReflectKill)
        {
            _reflectSkill = spec.id;
            _reflectUntil = std::max(_reflectUntil, now + std::chrono::milliseconds{spec.durationMs});
        }
        return {};
    }

    // 반사로 막을 수 있는 상태를 같은 시점에 한 번에(Resolve 가 맞는 사람마다 한 번 읽는다): 살아 있고 반사가 켜져 있으면 그 기술과 지금 HP
    // (막은 한 방 통지에 싣는다), 아니면 nullopt. 쓰러진 사람은 반사하지 않는다 -- 같은 Resolve 의 앞선 적중으로 쓰러졌으면 뒤 적중은 평소 길로
    // 가서 TakeDamage 가 버린다(리뷰 R1·C1-01).
    struct ReflectView
    {
        Common::SkillId skill;
        int32_t hp{};
    };
    [[nodiscard]] std::optional<ReflectView> GetReflectView(const Clock::time_point now) const noexcept
    {
        if (IsDead() || now >= _reflectUntil)
        {
            return std::nullopt;
        }
        return ReflectView{.skill = _reflectSkill, .hp = _hp};
    }

    // 시전이 끝났거나 취소됐다. 그 기술의 시전일 때만 푼다(늦게 온 다른 시전의 끝이 지금 시전을 풀지 않게).
    void EndCast(const Common::SkillId skill) noexcept
    {
        if (_castSkill == skill)
        {
            _castSkill = Common::SkillId{};
        }
    }

private:
    static void HandleAttack(const PlayerContext& context, const Common::C2ZAttack& packet);

    // TryAutoRevive 안에서만 부른다(확인과 부활이 한 잠금이어야 한다).
    void Revive() noexcept { _hp = _maxHp; }

    [[nodiscard]] bool ShouldAutoRevive(const Clock::time_point now) const noexcept
    {
        return _autoReviveDelay && CanRevive(now, *_autoReviveDelay);
    }

    int32_t _maxHp;   // 레벨이 오르면 바뀐다(ApplyLevel)
    int32_t _hp;
    Clock::time_point _diedAt{};
    const std::optional<std::chrono::milliseconds> _autoReviveDelay;
    const bool _immortal;
    uint8_t _level;   // 둘레에 보이는 레벨(플레이어). 정답은 Player 의 LevelModel(BASIC)이고 여기는 TICK 이 읽는 사본이다

    // 기술마다 다음에 쓸 수 있는 시각. 유닛이 쓰는 기술은 몇 개뿐이라(직업 4, 몬스터 2) 작은 정렬 배열이다.
    std::flat_map<Common::SkillId, Clock::time_point> _readyAt;

    // 시전 중인 기술(없으면 0). 시전 중엔 다른 기술을 받지 않는다.
    Common::SkillId _castSkill;

    // 반사 처치가 켜져 있는 끝 시각과 그 기술 번호(Docs/farming.html). 객체마다라 존을 옮기면(새 Player) 꺼진다.
    Clock::time_point _reflectUntil{};
    Common::SkillId _reflectSkill;
};
