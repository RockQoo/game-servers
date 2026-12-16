#pragma once

#include "Player/PlayerContext.h"
#include "Unit/UnitComponent.h"

#include "Server/Common/Gen/Move.h"
#include "Server/Common/Src/Combat.h"
#include "Server/Common/Src/Packet/ZonePackets.h"

// 전투는 두 단계(CombatResolver.h): 1단계 판정은 공격자 주인 레인(플레이어 BASIC, 몬스터 TICK)이 자기 쿨다운만 쓰고,
// HP 를 깎는 곳은 2단계(존 틱, 유닛 병렬 틱 뒤 한 스레드)뿐이다. 레벨(BASIC)·부활(TICK)도 HP 를 써서 이 칸의 잠금이 지킨다.
// 틱이 Self 인 이유: 부활할 유닛은 드물어 읽기 잠금으로 먼저 거르고, 부활 통지는 쓰기 잠금을 놓은 뒤에 한다.
class CombatComponent final
{
public:
    using Clock = std::chrono::steady_clock;

    static constexpr EUnitComponent kSlot = EUnitComponent::Combat;
    static constexpr ETickMode kTickMode = ETickMode::Self;

    // 자연 회복 한 번에 차는 양(classes.csv hp_regen·mp_regen). 주기는 존 설정(zone.cfg regen.interval_ms).
    struct Regen
    {
        int32_t hp{};
        int32_t mp{};

        [[nodiscard]] bool HasAny() const noexcept { return hp > 0 || mp > 0; }
    };

    // autoReviveDelay 없음 = 스스로 일어나지 않는다(몬스터는 AI 가 처음 자리로 데려가 일으킨다).
    // isImmortal: HP 가 바닥나면 쓰러지지 않고 다시 가득 찬다(테스트 몹). level: 몬스터는 0(그리지 않는다).
    // maxMp 0 = MP 를 쓰지 않는다(몬스터, max_mp 0 직업): 기술의 mp_cost 를 보지 않는다.
    // regen 을 기본 인자 {} 로 두지 않고 위임한다: clang 은 둘레 클래스 안에서 기본 멤버 초기화가 있는 중첩 struct 를 기본 인자로 못 쓴다(CWG 1397).
    CombatComponent(const int32_t maxHp, const std::optional<std::chrono::milliseconds> autoReviveDelay,
                    const bool isImmortal = false, const uint8_t level = 0, const int32_t maxMp = 0) noexcept
        : CombatComponent(maxHp, autoReviveDelay, isImmortal, level, maxMp, Regen{})
    {
    }

    CombatComponent(const int32_t maxHp, const std::optional<std::chrono::milliseconds> autoReviveDelay,
                    const bool isImmortal, const uint8_t level, const int32_t maxMp, const Regen regen) noexcept
        : _maxHp(maxHp)
        , _hp(maxHp)
        , _maxMp(std::max(maxMp, 0))
        , _mp(_maxMp)
        , _regen(regen)
        , _autoReviveDelay(autoReviveDelay)
        , _isImmortal(isImmortal)
        , _level(level)
    {
    }

    static void RegisterHandlers(PlayerPacketDispatcher& packetDispatcher);

    static void Tick(Core::RwLocked<CombatComponent>& self, Unit& owner, const UnitTickContext& context);

    [[nodiscard]] int32_t GetHp() const noexcept { return _hp; }
    [[nodiscard]] bool IsDead() const noexcept { return _hp <= 0; }

    // 묶어 읽기: -> 를 여러 번 쓰면 잠금도 여러 번이고 값끼리 시점이 다르다.
    struct HpView
    {
        int32_t hp{};
        int32_t maxHp{};

        [[nodiscard]] bool IsDead() const noexcept { return hp <= 0; }
        [[nodiscard]] float Ratio() const noexcept
        {
            return maxHp > 0 ? static_cast<float>(hp) / static_cast<float>(maxHp) : 0.0f;
        }
    };
    [[nodiscard]] HpView GetHpView() const noexcept { return HpView{.hp = _hp, .maxHp = _maxHp}; }

    // seq: MP·최대 MP 를 바꿀 때마다 1 올린다. 값과 같은 잠금에서 읽어, 늦게 닿은 옛 통지를 받는 쪽이 버리게 한다(Z2CMpNotify).
    struct MpView
    {
        int32_t mp{};
        int32_t maxMp{};
        uint32_t seq{};
    };
    [[nodiscard]] MpView GetMpView() const noexcept { return MpView{.mp = _mp, .maxMp = _maxMp, .seq = _mpSeq}; }

    struct ResourceView
    {
        HpView hp;
        MpView mp;
    };
    [[nodiscard]] ResourceView GetResourceView() const noexcept { return ResourceView{GetHpView(), GetMpView()}; }

    // 본인에게만(Z2CMpNotify). MP 를 쓰지 않는 유닛(maxMp 0)·클라이언트 없는 유닛·존 이동 중인 사람은 보내지 않는다.
    static void SendMp(const Zone& zone, const Unit& owner, const MpView mp);
    // 둘레(Near, 본인 포함)에. 고스트 목록에 넣지 않았다: 경계 너머 관찰자는 다음 피격·부활 통지 때 맞춘다.
    static void NotifyHp(const Zone& zone, const Unit& owner, const HpView hp);
    // 본인에게만 지금 HP·MP 를 한 번(입장, 존 이동 표시를 푼 뒤): 존 이동 중에 막힌 본인 통지를 다시 맞춘다. HP 는 묶음, MP 는 바로.
    static void SendOwnResources(const Zone& zone, const Unit& owner);

    struct AppearView
    {
        HpView hp;
        uint8_t level{};
    };
    [[nodiscard]] AppearView GetAppearView() const noexcept { return AppearView{GetHpView(), _level}; }

    // 현재 HP·MP 규칙: 레벨 업(shouldHealToFull)은 살아 있으면 가득(쓰러져 있으면 그대로, 부활 때 새 최대로 찬다), 롤백은 새 최대를
    // 넘는 만큼만 자른다(가득 채운 것은 되돌리지 않는다 -- 이전 값을 들고 있지 않다).
    ResourceView ApplyLevel(const uint8_t level, const int32_t maxHp, const int32_t maxMp,
                            const bool shouldHealToFull) noexcept
    {
        _level = level;
        _maxHp = std::max(maxHp, 1);
        _maxMp = std::max(maxMp, 0);
        ++_mpSeq;
        if (!IsDead())
        {
            _hp = shouldHealToFull ? _maxHp : std::min(_hp, _maxHp);
            _mp = shouldHealToFull ? _maxMp : std::min(_mp, _maxMp);
        }
        else
        {
            _mp = std::min(_mp, _maxMp);
        }
        return GetResourceView();
    }

    // 물약. 생존·"찰 것이 있나" 확인과 채우기가 한 잠금이어야 그 사이 쓰러지거나 가득 찬 채 먹지 않는다.
    enum class EHealRefusal : uint8_t { Dead, NothingToFill };
    [[nodiscard]] std::expected<ResourceView, EHealRefusal> TryHeal(const int32_t hp, const int32_t mp) noexcept
    {
        if (IsDead())
        {
            return std::unexpected(EHealRefusal::Dead);
        }
        const auto nextHp = std::min(_maxHp, _hp + std::max(hp, 0));
        const auto nextMp = std::min(_maxMp, _mp + std::max(mp, 0));
        if (nextHp == _hp && nextMp == _mp)
        {
            return std::unexpected(EHealRefusal::NothingToFill);
        }
        if (nextMp != _mp)
        {
            ++_mpSeq;
        }
        _hp = nextHp;
        _mp = nextMp;
        return GetResourceView();
    }

    // 자연 회복은 주기의 박자마다 한 번이다(가득 차 있어도 박자는 지나간다). 쓰러져 있으면 차지 않는다.
    [[nodiscard]] bool IsRegenDue(const Clock::time_point now) const noexcept
    {
        return _regen.HasAny() && now >= _nextRegenAt;
    }

    struct RegenResult
    {
        ResourceView now;
        bool isHpChanged{};
        bool isMpChanged{};
    };
    [[nodiscard]] std::optional<RegenResult> TryRegen(const Clock::time_point now,
                                                      const std::chrono::milliseconds interval) noexcept
    {
        if (!IsRegenDue(now))
        {
            return std::nullopt;
        }
        _nextRegenAt = now + interval;
        if (IsDead())
        {
            return std::nullopt;
        }
        const auto before = GetResourceView();
        _hp = std::min(_maxHp, _hp + _regen.hp);
        _mp = std::min(_maxMp, _mp + _regen.mp);
        const bool isMpChanged = _mp != before.mp.mp;
        if (isMpChanged)
        {
            ++_mpSeq;
        }
        return RegenResult{GetResourceView(), _hp != before.hp.hp, isMpChanged};
    }

    struct StateView
    {
        HpView hp;
        bool isCasting{};
    };
    [[nodiscard]] StateView GetStateView() const noexcept { return StateView{GetHpView(), _castSkill.IsValid()}; }

    struct Hit
    {
        int32_t damage{};
        int32_t hpAfter{};
        bool isKilled{};
        // 회피 무적 중이라 깎지 않았다(damage 0)
        bool isDodged{};
    };

    // 통지의 damage 는 실제 깎인 양이다(남은 HP 보다 큰 피해는 남은 만큼).
    // isImmortalNow: 이 한 방만 죽지 않는 대상처럼 다룬다(훈련장 안 플레이어).
    [[nodiscard]] std::optional<Hit> TakeDamage(const int32_t damage, const Clock::time_point now,
                                                const bool isImmortalNow = false) noexcept
    {
        if (IsDead())
        {
            return std::nullopt;
        }
        if (now < _invulnUntil)
        {
            return Hit{.damage = 0, .hpAfter = _hp, .isKilled = false, .isDodged = true};
        }

        const int32_t before = _hp;
        _hp = std::max(_hp - std::max(damage, 0), 0);
        if (_hp == 0 && (_isImmortal || isImmortalNow))
        {
            // 깎인 양은 그대로 알린다
            _hp = _maxHp;
            return Hit{before, _hp, false};
        }
        if (_hp == 0)
        {
            _diedAt = now;
        }
        return Hit{before - _hp, _hp, _hp == 0};
    }

    // 회피: 쿨다운을 보고 쓰면 무적을 건다. 받은 시각이 흔들려 클라이언트 간격(DodgeCooldownMs)보다 좁게 올 수 있어 여유를 둔다.
    static constexpr auto kDodgeCooldownSlack = std::chrono::milliseconds{200};

    [[nodiscard]] bool TryBeginDodge(const Clock::time_point now) noexcept
    {
        if (IsDead() || now + kDodgeCooldownSlack < _dodgeReadyAt)
        {
            return false;
        }
        _dodgeReadyAt = now + std::chrono::milliseconds{Common::kDodgeCooldownMs};
        _invulnUntil = now + std::chrono::milliseconds{Common::kDodgeInvulnMs};
        return true;
    }

    // 이동 칸이 회피를 거절했으면 무적만 거둔다(쿨다운은 쓴 채로).
    void CancelDodgeInvuln() noexcept { _invulnUntil = {}; }

    [[nodiscard]] bool CanRevive(const Clock::time_point now,
                                 const std::chrono::milliseconds respawnDelay) const noexcept
    {
        return IsDead() && now - _diedAt >= respawnDelay;
    }

    struct TickDue
    {
        bool shouldRevive{};
        bool shouldRegen{};
    };
    [[nodiscard]] TickDue GetTickDue(const Clock::time_point now) const noexcept
    {
        return TickDue{ShouldAutoRevive(now), IsRegenDue(now)};
    }

    // 확인과 부활이 한 잠금 안이다(Tick 이 읽기 잠금으로 거른 뒤 다시 본다).
    [[nodiscard]] std::optional<ResourceView> TryAutoRevive(const Clock::time_point now) noexcept
    {
        if (!ShouldAutoRevive(now))
        {
            return std::nullopt;
        }
        Revive();
        return GetResourceView();
    }

    // 살아 있으면 의미 없다.
    [[nodiscard]] Clock::time_point GetDiedAt() const noexcept { return _diedAt; }

    // noexcept 가 아니다: 처음 쓰는 기술은 표에 넣으며 할당한다.
    [[nodiscard]] bool TryUseSkill(const Common::SkillId skill, const Clock::time_point now,
                                   const std::chrono::milliseconds cooldown)
    {
        auto& readyAt = _readyTimes[skill];
        if (now < readyAt)
        {
            return false;
        }
        readyAt = now + cooldown;
        return true;
    }

    // 몬스터 AI 가 광역의 대상 찾기 전에 먼저 본다.
    [[nodiscard]] bool IsSkillReady(const Common::SkillId skill, const Clock::time_point now) const noexcept
    {
        return !_castSkill.IsValid() && IsCooldownOver(skill, now);
    }

    // 시전 중 표시는 대기열에 들어가는 범위 기술(시전 또는 늦은 타격)만, 마지막 타격·취소 때 CombatResolver 가 푼다.
    // 한 대상 기술은 castMs 가 있어도 시전 중으로 표시하지 않는다: 바로 판정이라 EndCast 를 부를 곳이 없어,
    // ValidateSkill 을 거치지 않은 SkillSpec 이 와도 표시가 영영 남지 않게.
    // MP 는 쿨다운 확인 뒤·쿨다운 쓰기 전에 본다: 모자라 거절된 기술이 쿨다운을 태우지 않게. 시전이 취소돼도 돌려주지 않는다(쿨다운과 같다).
    [[nodiscard]] std::expected<void, Common::EAttackReject> TryBeginSkill(const Common::SkillId skill,
                                                                           const Common::SkillSpec& spec,
                                                                           const Clock::time_point now)
    {
        if (_castSkill.IsValid())
        {
            return std::unexpected(Common::EAttackReject::Casting);
        }
        if (!IsCooldownOver(skill, now))
        {
            return std::unexpected(Common::EAttackReject::Cooldown);
        }
        const bool shouldPayMp = _maxMp > 0 && spec.mpCost > 0;
        if (shouldPayMp && _mp < spec.mpCost)
        {
            return std::unexpected(Common::EAttackReject::NotEnoughMp);
        }
        (void)TryUseSkill(skill, now, std::chrono::milliseconds{spec.cooldownMs});
        if (shouldPayMp)
        {
            _mp -= spec.mpCost;
            ++_mpSeq;
        }
        if (spec.IsArea() && (spec.castMs > 0 || spec.HasDelayedHits()))
        {
            _castSkill = skill;
        }
        return {};
    }

    // 생존 확인과 켜기가 한 잠금 안이다: 밖에서 IsDead() 를 따로 보면 그 사이 쓰러진 채 켜지고 쿨다운을 쓴다.
    [[nodiscard]] std::expected<void, Common::EAttackReject> TryBeginSelfEffect(const Common::SkillSpec& spec,
                                                                               const Clock::time_point now)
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

    // 생존·반사를 한 잠금으로 본다: 같은 Resolve 의 앞선 적중으로 쓰러졌으면 반사하지 않고 평소 길로 가 TakeDamage 가 버린다.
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

    // 그 기술의 시전일 때만 푼다: 늦게 온 다른 시전의 끝이 지금 시전을 풀지 않게.
    void EndCast(const Common::SkillId skill) noexcept
    {
        if (_castSkill == skill)
        {
            _castSkill = Common::SkillId{};
        }
    }

private:
    static void HandleAttack(const PlayerContext& context, const Common::C2ZAttack& packet);
    static void TickRevive(Core::RwLocked<CombatComponent>& self, Unit& owner, const UnitTickContext& context);
    static void TickRegen(Core::RwLocked<CombatComponent>& self, Unit& owner, const Zone& zone,
                          const Clock::time_point now);

    [[nodiscard]] bool IsCooldownOver(const Common::SkillId skill, const Clock::time_point now) const noexcept
    {
        const auto found = _readyTimes.find(skill);
        return found == _readyTimes.end() || now >= found->second;
    }

    // TryAutoRevive 안에서만(확인과 부활이 한 잠금이어야 한다).
    void Revive() noexcept
    {
        _hp = _maxHp;
        _mp = _maxMp;
        ++_mpSeq;
    }

    [[nodiscard]] bool ShouldAutoRevive(const Clock::time_point now) const noexcept
    {
        return _autoReviveDelay && CanRevive(now, *_autoReviveDelay);
    }

    int32_t _maxHp;
    int32_t _hp;
    int32_t _maxMp;
    int32_t _mp;
    uint32_t _mpSeq{0};
    const Regen _regen;
    Clock::time_point _nextRegenAt{};
    Clock::time_point _diedAt{};
    const std::optional<std::chrono::milliseconds> _autoReviveDelay;
    const bool _isImmortal;
    // 정답은 LevelModel(BASIC 전용)이고 여기는 출현 통지(다른 레인)가 읽는 사본이다
    uint8_t _level;

    // 유닛이 쓰는 기술은 몇 개뿐이라(직업 4, 몬스터 2) 작은 정렬 배열이다.
    std::flat_map<Common::SkillId, Clock::time_point> _readyTimes;

    Common::SkillId _castSkill;

    // 객체마다라 존을 옮기면(새 Player) 꺼진다.
    Clock::time_point _reflectUntil{};
    Clock::time_point _dodgeReadyAt{};
    Clock::time_point _invulnUntil{};
    Common::SkillId _reflectSkill;
};
