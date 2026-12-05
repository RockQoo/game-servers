#pragma once

#include "Player/PlayerContext.h"
#include "Unit/UnitComponent.h"

#include "Server/Common/Src/Combat.h"
#include "Server/Common/Src/Packet/ClientPackets.h"

// 유닛 하나의 HP 와 기술 쿨다운. 플레이어와 몬스터가 같은 것을 쓴다.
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
    CombatComponent(const int32_t maxHp, const std::optional<std::chrono::milliseconds> autoReviveDelay,
                    const bool immortal = false) noexcept
        : _maxHp(maxHp)
        , _hp(maxHp)
        , _autoReviveDelay(autoReviveDelay)
        , _immortal(immortal)
    {
    }

    // 이 컴포넌트가 받는 클라이언트 패킷을 표에 올린다. 기동 때 한 번.
    static void RegisterHandlers(PlayerPacketDispatcher& packetDispatcher);

    static void Tick(Core::RwLocked<CombatComponent>& self, Unit& owner, const UnitTickContext& context);

    [[nodiscard]] int32_t GetMaxHp() const noexcept { return _maxHp; }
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

    void Revive() noexcept { _hp = _maxHp; }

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

    // 쿨다운이 끝났으면 지금부터 다시 세고 true. 1단계(판정)에서 공격한 쪽이 부른다.
    [[nodiscard]] bool TryUseSkill(const Common::ESkill skill, const Clock::time_point now,
                                   const std::chrono::milliseconds cooldown) noexcept
    {
        auto& readyAt = _readyAt.at(std::to_underlying(skill));
        if (now < readyAt)
        {
            return false;
        }
        readyAt = now + cooldown;
        return true;
    }

private:
    static void HandleAttack(const PlayerContext& context, const Common::C2ZAttack& packet);

    [[nodiscard]] bool ShouldAutoRevive(const Clock::time_point now) const noexcept
    {
        return _autoReviveDelay && CanRevive(now, *_autoReviveDelay);
    }

    const int32_t _maxHp;
    int32_t _hp;
    Clock::time_point _diedAt{};
    const std::optional<std::chrono::milliseconds> _autoReviveDelay;
    const bool _immortal;

    // 기술마다 다음에 쓸 수 있는 시각.
    std::array<Clock::time_point, Common::kSkills.size()> _readyAt{};
};
