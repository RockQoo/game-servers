#pragma once

#include "Unit/Unit.h"

// 시야 격자에만 들고(Zone 고스트 표가 소유) 컨테이너에는 없다: FindUnit 으로 안 잡혀 줍기 대상이 아니고, 때릴 때는
// Zone::FindGhost 길(경계 너머 전투)로만 간다. 위치를 이동 칸에 두어 평소 Near/Far 이동 통지를 그대로 탄다.
// HP 가 원자값인 이유: TICK 이 쓰고 BASIC(입장 때 전체 시야, 경계 너머 공격 판정)이 읽는다.
class GhostUnit final : public Unit
{
public:
    explicit GhostUnit(const Common::UnitAppearInfo& info)
        : Unit(info.unitId, EType::Ghost, Common::ZoneId{}, info.position.x, info.position.y)
        , _kind(info.kind)
        , _variant(info.variant)
        , _hp(info.hp)
        , _maxHp(info.maxHp)
        , _level(info.level)
    {
    }

    [[nodiscard]] Common::EUnitKind GetKind() const noexcept { return _kind; }

    [[nodiscard]] uint8_t GetVariant() const noexcept override { return _variant; }

    [[nodiscard]] int32_t GetHp() const noexcept { return _hp.load(std::memory_order_relaxed); }

    void SetHp(const int32_t hp, const int32_t maxHp, const uint8_t level) noexcept
    {
        _hp.store(hp, std::memory_order_relaxed);
        _maxHp.store(maxHp, std::memory_order_relaxed);
        _level.store(level, std::memory_order_relaxed);
    }

    [[nodiscard]] Common::UnitAppearInfo Describe() const override
    {
        return Common::UnitAppearInfo{GetUnitId(), _kind, _variant, GetPosition(),
                                      _hp.load(std::memory_order_relaxed), _maxHp.load(std::memory_order_relaxed),
                                      _level.load(std::memory_order_relaxed)};
    }

private:
    const Common::EUnitKind _kind;
    const uint8_t _variant;
    std::atomic<int32_t> _hp;
    std::atomic<int32_t> _maxHp;
    std::atomic<uint8_t> _level;
};
