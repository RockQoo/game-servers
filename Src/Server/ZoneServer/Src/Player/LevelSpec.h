#pragma once

// 레벨 하나의 수치(Shared/Data/levels.csv 한 줄, Docs/levels.html). 표는 GameData 가 들고 있고, 플레이어의 LevelModel 이 표 전체(span)를 본다.
//
//   expToNext   이 레벨에서 다음 레벨까지 모아야 하는 경험치. 0 = 최대 레벨(마지막 줄만)
//   hpPct       직업 최대 HP(classes.csv hp)에 곱하는 백분율. 레벨 1 은 100
//   attackPct   플레이어 기술 피해(skills.csv damage)에 곱하는 백분율. 레벨 1 은 100. 몬스터 피해·반사 처치에는 곱하지 않는다
//
// 직업마다 따로 두지 않는다 -- 백분율이라 직업 사이의 차이(기사 HP 150 / 마법사 90)가 레벨이 올라도 같은 비율로 남는다.
struct LevelSpec
{
    using Key = uint8_t;   // GetGameData().Get<LevelSpec>(level)

    uint8_t level{1};
    int32_t expToNext{};
    int32_t hpPct{100};
    int32_t attackPct{100};

    [[nodiscard]] constexpr bool IsMax() const noexcept { return expToNext == 0; }

    // 직업 최대 HP 에 백분율을 곱한 값(버림, 1 이상).
    [[nodiscard]] constexpr int32_t ScaleHp(const int32_t baseHp) const noexcept
    {
        return std::max<int32_t>(1, static_cast<int32_t>(static_cast<int64_t>(baseHp) * hpPct / 100));
    }

    // 기술 피해에 백분율을 곱한 값(버림). 피해 0 인 기술(자기 효과)은 0 그대로.
    [[nodiscard]] constexpr int32_t ScaleDamage(const int32_t baseDamage) const noexcept
    {
        return static_cast<int32_t>(static_cast<int64_t>(baseDamage) * attackPct / 100);
    }
};

// 표 없이 세우는 테스트·표가 비었을 때의 한 줄: 레벨 1 이 곧 최대(경험치를 모으지 않는다), 수치 그대로.
inline constexpr LevelSpec kFlatLevelSpec{.level = 1, .expToNext = 0, .hpPct = 100, .attackPct = 100};
