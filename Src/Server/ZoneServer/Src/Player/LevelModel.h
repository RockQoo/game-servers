#pragma once

#include "Player/LevelSpec.h"
#include "Player/PlayerModel.h"

#include "Server/Common/Src/ErrorCode.h"
#include "Server/Common/Src/LevelInfo.h"

namespace Core
{
    class UnitOfWork;
}

// 플레이어 한 명의 레벨·경험치(Docs/levels.html). 지갑(CurrencyModel)과 같은 모양이다:
//
//   - **BASIC 레인 전용, 잠금 없음**(kLocked 를 적지 않았다). 바꾸는 곳은 처치 경험치 지급(PlayerLevel::GrantKillExp, 처치자 BASIC)과 그 되돌리기
//     (PlayerLevel::Rollback, 같은 레인)뿐이고, 읽는 곳도 BASIC(공격 피해 백분율, 입장 스냅샷)이다. 둘레에 보이는 레벨(출현 통지)은
//     TICK 이 읽으므로 여기가 아니라 전투 칸(CombatComponent::ApplyLevel)에 한 벌 둔다.
//   - **시작 상태는 생성자로만.** W2ZEnterZone 이 실어 온 값(World 캐시 = DB)을 PlayerLevel::Init 이 그대로 넣는다.
//   - **값을 바꾸는 유일한 통로는 SetTracked** -- 이전 값 포착 -> 태스크(LevelUpdateTask) 기록 -> 대입. 롤백은 이전 값을 그대로 되돌린다.
//
// 표(levels.csv)는 span 으로 들고 있는다(GameData 가 프로세스 끝까지 산다, 테스트는 자기 배열). level 은 표의 줄 번호 + 1 이다.
// 저장된 레벨이 표보다 높으면(표를 줄였다) 값은 그대로 두고 수치만 마지막 줄을 쓰며 더 모으지 않는다 -- 값을 고치면 World 캐시와 갈린다.
class LevelModel
{
public:
    static constexpr EPlayerModel kSlot = EPlayerModel::Level;

    LevelModel(const Common::LevelInfo start, const std::span<const LevelSpec> table) noexcept
        : _info(start)
        , _table(table)
    {
    }

    [[nodiscard]] const Common::LevelInfo& Get() const noexcept { return _info; }

    // 지금 레벨의 수치(최대 HP·피해 백분율). 표에 없는 레벨이면 가장 가까운 줄, 표가 비었으면 kFlatLevelSpec.
    [[nodiscard]] const LevelSpec& Spec() const noexcept { return SpecOf(_info.level); }

    // 더 모을 수 없다(지금 레벨이 표의 마지막 줄 이상).
    [[nodiscard]] bool IsMaxLevel() const noexcept { return Spec().IsMax(); }

    // 경험치를 더한다. 필요한 양을 채우면 레벨이 오르고 넘친 만큼만 남는다(한 번에 여러 레벨도). 최대 레벨에 닿으면 exp 는 0 에 멈추고
    // 그 뒤 지급은 아무것도 바꾸지 않는다(태스크도 없다). 음수는 InvalidExpAmount, 0 은 바꾸지 않고 Success.
    // 오른 레벨 수를 돌려준다(0 이면 경험치만 늘었다). 실패면 아무 상태도 바꾸지 않는다.
    [[nodiscard]] std::expected<int32_t, EErrorCode> AddExp(const int32_t amount, Core::UnitOfWork& unitOfWork);

    // 절대값을 넣는다. 롤백(LevelUpdateTask 의 Prev)이 쓴다.
    void SetLevel(const Common::LevelInfo value, Core::UnitOfWork& unitOfWork);

private:
    [[nodiscard]] const LevelSpec& SpecOf(const uint8_t level) const noexcept;

    void SetTracked(const Common::LevelInfo value, Core::UnitOfWork& unitOfWork);

    Common::LevelInfo _info;
    std::span<const LevelSpec> _table;
};
