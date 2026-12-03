#pragma once

#include "Server/Common/Src/Combat.h"

// 유닛 하나의 HP 와 기술 쿨다운. 플레이어와 몬스터가 같이 쓴다.
//
// **HP 는 여러 레인이 동시에 깎는다** -- 플레이어 공격은 공격한 사람의 BASIC 레인에서, 몬스터 공격은
// TICK 레인의 병렬 틱에서 온다. 그래서 HP 는 원자 변수이고 깎기는 CAS 다. "이미 죽은 대상을 또 죽이는"
// 일이 없고, 죽인 공격은 정확히 하나다(killed 가 한 번만 true).
//
// **쿨다운은 주인 레인 전용이다** -- 플레이어는 자기 BASIC 레인(owner = playerId), 몬스터는 TICK 레인만
// 자기 쿨다운을 본다. 그래서 잠금이 없다.
class CombatModel final
{
public:
    using Clock = std::chrono::steady_clock;

    explicit CombatModel(const int32_t maxHp) noexcept
        : _maxHp(maxHp)
        , _hp(maxHp)
    {
    }

    [[nodiscard]] int32_t GetMaxHp() const noexcept { return _maxHp; }
    [[nodiscard]] int32_t GetHp() const noexcept { return _hp.load(std::memory_order_acquire); }
    [[nodiscard]] bool IsDead() const noexcept { return GetHp() <= 0; }

    struct Hit
    {
        int32_t damage{};
        int32_t hpAfter{};
        bool killed{};
    };

    // 이미 죽어 있으면 nullopt. 남은 HP 보다 큰 피해는 남은 만큼만 깎는다(통지의 damage 가 실제 깎인 양).
    [[nodiscard]] std::optional<Hit> TakeDamage(const int32_t damage, const Clock::time_point now) noexcept
    {
        int32_t current = _hp.load(std::memory_order_acquire);
        int32_t next = 0;
        do
        {
            if (current <= 0)
            {
                return std::nullopt;
            }
            next = std::max(current - std::max(damage, 0), 0);
        }
        while (!_hp.compare_exchange_weak(current, next, std::memory_order_acq_rel));

        if (next == 0)
        {
            // 죽인 공격만 여기 온다(CAS 가 0 으로 만든 쪽은 하나뿐). 부활 시각의 기준이다.
            _diedAt.store(now, std::memory_order_release);
        }
        return Hit{current - next, next, next == 0};
    }

    // 죽은 지 respawnDelay 가 지났나. 살아 있으면 false.
    [[nodiscard]] bool CanRevive(const Clock::time_point now, const std::chrono::milliseconds respawnDelay) const noexcept
    {
        return IsDead() && now - _diedAt.load(std::memory_order_acquire) >= respawnDelay;
    }

    // 부활. 주인의 틱이 부른다. 다른 레인의 공격은 HP 가 0 인 동안 CAS 에서 걸러지므로 겹쳐도 안전하다.
    void Revive() noexcept { _hp.store(_maxHp, std::memory_order_release); }

    // 쿨다운이 끝났으면 지금부터 다시 세고 true. **주인 레인에서만 부른다.**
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
    const int32_t _maxHp;
    std::atomic<int32_t> _hp;
    std::atomic<Clock::time_point> _diedAt{};

    // 기술마다 다음에 쓸 수 있는 시각. 주인 레인 전용.
    std::array<Clock::time_point, Common::kSkills.size()> _readyAt{};
};
