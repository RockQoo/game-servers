#pragma once

// levels.csv 한 줄(Docs/levels.html). expToNext 0 = 최대 레벨(마지막 줄만). attackPct 는 몬스터 피해·반사 처치에는 곱하지 않는다.
// 직업마다 따로 두지 않는다: 백분율이라 직업 사이 차이가 레벨이 올라도 같은 비율로 남는다.
struct LevelSpec
{
    // GetGameData().Get<LevelSpec>(level)
    using Key = uint8_t;

    // 백분율 수치의 기준(100 = 직업 수치 그대로)
    static constexpr int32_t kHundredPercent = 100;

    uint8_t level{1};
    int32_t expToNext{};
    int32_t hpPct{kHundredPercent};
    int32_t attackPct{kHundredPercent};
    int32_t mpPct{kHundredPercent};

    [[nodiscard]] constexpr bool IsMax() const noexcept { return expToNext == 0; }

    [[nodiscard]] constexpr int32_t ScaleHp(const int32_t baseHp) const noexcept
    {
        return std::max<int32_t>(1, static_cast<int32_t>(static_cast<int64_t>(baseHp) * hpPct / kHundredPercent));
    }

    // 0 은 0 그대로(MP 를 쓰지 않는 직업은 레벨이 올라도 쓰지 않는다).
    [[nodiscard]] constexpr int32_t ScaleMp(const int32_t baseMp) const noexcept
    {
        return baseMp <= 0
            ? 0
            : std::max<int32_t>(1, static_cast<int32_t>(static_cast<int64_t>(baseMp) * mpPct / kHundredPercent));
    }

    [[nodiscard]] constexpr int32_t ScaleDamage(const int32_t baseDamage) const noexcept
    {
        return static_cast<int32_t>(static_cast<int64_t>(baseDamage) * attackPct / kHundredPercent);
    }
};

// 표 없이 세우는 테스트·빈 표용: 레벨 1 이 곧 최대다.
inline constexpr LevelSpec kFlatLevelSpec{.level = 1, .expToNext = 0, .hpPct = LevelSpec::kHundredPercent,
                                       .attackPct = LevelSpec::kHundredPercent, .mpPct = LevelSpec::kHundredPercent};
