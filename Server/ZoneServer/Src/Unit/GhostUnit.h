#pragma once

#include "Unit/Unit.h"

// 옆 존 유닛의 복제(고스트). 옆 존이 틱마다 보내 주는 상태(Common::GhostState)를 그대로 들고 있다.
//
// **시야 격자에만 들어간다**(Zone 의 고스트 표가 소유한다). 컨테이너에 없으므로 틱을 받지 않고, FindUnit 으로
// 찾을 수 없어 공격·줍기 대상이 되지 않는다. 종류가 Ghost 라 몬스터의 대상 찾기와 통지 받는 사람에서도 빠진다.
// 클라이언트에는 원래 종류(플레이어·몬스터)로 보인다.
//
// 위치는 다른 유닛처럼 이동 칸(MoveComponent)에 두어, 틱 끝의 이동 통지(Near 틱마다, Far 몇 틱에 한 번)를 그대로 탄다.
// HP 는 TICK 레인이 쓰고 BASIC(입장 때 전체 시야)이 읽으므로 원자 값으로 든다.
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

    // 원래 종류. 진짜 유닛이 고스트로 바뀌었다가 다시 진짜가 되는지 볼 때 쓴다.
    [[nodiscard]] Common::EUnitKind GetKind() const noexcept { return _kind; }

    [[nodiscard]] uint8_t GetVariant() const noexcept override { return _variant; }

    // 마지막 조각의 HP. 경계 너머 공격 판정(BASIC)이 "이미 쓰러졌나"를 본다.
    [[nodiscard]] int32_t GetHp() const noexcept { return _hp.load(std::memory_order_relaxed); }

    // 조각마다 HP·최대 HP·레벨을 고친다(레벨이 오르면 최대 HP 와 같이 바뀐다).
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
