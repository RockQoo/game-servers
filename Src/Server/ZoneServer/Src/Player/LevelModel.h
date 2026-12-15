#pragma once

#include "Player/LevelSpec.h"
#include "Player/PlayerModel.h"

#include "Server/Common/Gen/Error.h"
#include "Server/Common/Src/LevelInfo.h"

namespace Core
{
    class UnitOfWork;
}

// 잠그지 않는다: 바꾸고 읽는 곳이 그 사람 BASIC 레인뿐이다. 둘레에 보이는 레벨은 TICK 이 읽어 전투 칸(CombatComponent::ApplyLevel)에 한 벌 둔다.
// 레벨이 오르면 전투 칸의 최대 HP 가 늘고, 살아 있으면 가득 찬다(CombatComponent::ApplyLevel).
// span 으로 드는 표는 GameData 가 프로세스 끝까지 산다. 저장된 레벨이 표보다 높으면(표를 줄였다) 값은 두고 마지막 줄 수치를 쓴다 -- 고치면 World 캐시와 갈린다.
class LevelModel
{
public:
    static constexpr EPlayerModel kSlot = EPlayerModel::Level;

    LevelModel(const Common::LevelInfo start, const std::span<const LevelSpec> levelSpecs) noexcept
        : _info(start)
        , _levelSpecs(levelSpecs)
    {
    }

    [[nodiscard]] const Common::LevelInfo& Get() const noexcept { return _info; }

    // 표에 없는 레벨이면 가장 가까운 줄, 표가 비었으면 kFlatLevelSpec.
    [[nodiscard]] const LevelSpec& Spec() const noexcept { return SpecOf(_info.level); }

    [[nodiscard]] bool IsMaxLevel() const noexcept { return Spec().IsMax(); }

    // 오른 레벨 수를 돌려준다. 최대 레벨에 닿으면 exp 는 0 에 멈추고 그 뒤 지급은 태스크도 남기지 않는다.
    [[nodiscard]] std::expected<int32_t, EErrorCode> AddExp(const int32_t amount, Core::UnitOfWork& unitOfWork);

    // 롤백(LevelUpdateTask 의 Prev)이 쓴다.
    void SetLevel(const Common::LevelInfo value, Core::UnitOfWork& unitOfWork);

private:
    [[nodiscard]] const LevelSpec& SpecOf(const uint8_t level) const noexcept;

    void SetTracked(const Common::LevelInfo value, Core::UnitOfWork& unitOfWork);

    Common::LevelInfo _info;
    std::span<const LevelSpec> _levelSpecs;
};
