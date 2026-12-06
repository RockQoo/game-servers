#pragma once

#include "Player/LevelSpec.h"

namespace Core
{
    class CsvFile;
}

// 레벨 테이블 Data/levels.csv(Docs/levels.html). 서버와 클라이언트(LevelTable.cs)·StressBot 이 **같은 파일**을 읽는다.
//
//   레벨마다 한 줄: level, exp_to_next(0 = 최대 레벨), hp_pct, attack_pct
//
// Load : 줄마다 형식·범위, level 겹침, **1 부터 빈 칸 없이**(LevelModel 이 level - 1 로 줄을 찾는다), 레벨 1 은 hp_pct·attack_pct 100
//        (직업 수치 그대로 시작), exp_to_next 는 **마지막 줄만 0**(중간에 0 이 있으면 그 뒤 줄에 닿지 못하고, 마지막이 0 이 아니면 최대
//        레벨이 없다). 다른 표를 보지 않으므로 PostLoad 는 없다.
//
// 틀린 값은 파일:줄과 함께 던진다(ClassTable 과 같다).
class LevelTable final
{
public:
    void Load(const Core::CsvFile& file);

    [[nodiscard]] const LevelSpec* Find(const uint8_t level) const noexcept;

    // level 1 부터 순서대로(빈 칸 없음). LevelModel 이 이 span 을 들고 있는다.
    [[nodiscard]] std::span<const LevelSpec> All() const noexcept { return _levels; }

private:
    std::vector<LevelSpec> _levels;
};
