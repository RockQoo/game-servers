#pragma once

#include <type_traits>

#include "Player/PlayerContext.h"

#include "Server/Core/Src/Task/ITask.h"
#include "Server/Core/Src/Task/PairedTask.h"

namespace Common
{
    struct W2ZEnterZone;
    struct Z2CPlayerSnapshot;
}

namespace Core
{
    class RollbackUnitOfWork;
}

struct UnitTickContext;
class ZoneUnitOfWork;

// 콘텐츠 함수를 부르는 자리는 여기 하나다(Player·입장 처리는 콘텐츠를 모른다). 콘텐츠를 늘리면 .cpp 의 해당 함수에 한 줄씩
// (모델이 있으면 EPlayerModel·kSlot·.cpp 의 static_assert 에도 한 줄).
class PlayerContents final
{
public:
    PlayerContents() = delete;

    static void Register(PlayerPacketDispatcher& packetDispatcher);

    // 전제: TryAddUnit 전에 부른다(빈 칸을 다른 레인이 못 보게). 되돌아온 입장에는 부르지 않는다(살아 있는 Player 가 권위다).
    static void Init(Player& player, Common::W2ZEnterZone& packet);

    // TICK 레인, 다른 플레이어와 동시에. 할 일이 없으면 작업 단위를 열지 않는다(열 때마다 RUID 하나를 태우는데 빈 틱이 대부분이다).
    static void Tick(Player& player, const UnitTickContext& context);

    static void Rollback(Player& player, const Core::ITask& task, Core::RollbackUnitOfWork& sink);

    // 콘텐츠 Rollback 의 틀: 람다 매개변수 타입(태스크 타입)이 종류와 맞는 람다 하나를 부르고, 맞는 것이 없으면 Error 로그.
    template <typename... TRollbacks>
    static void RollbackAs(const Core::ITask& task, TRollbacks&&... rollbacks)
    {
        if (!(TryRollbackAs(task, rollbacks) || ...))
        {
            LogUnknownRollback(task);
        }
    }

    static void LogUnknownRollback(const Core::ITask& task);

    // 잠금 있는 모델은 콘텐츠마다 한 문장씩 읽는다(한 식 두 잠금이 되지 않게).
    static void OutSnapshot(const Player& player, Common::Z2CPlayerSnapshot& snapshot);

private:
    template <typename TMember>
    struct RollbackTaskOf;
    template <typename TLambda, typename TTask>
    struct RollbackTaskOf<void (TLambda::*)(const TTask&) const>
    {
        using Type = TTask;
    };

    template <typename TRollback>
    [[nodiscard]] static bool TryRollbackAs(const Core::ITask& task, TRollback& rollback)
    {
        using TTask = typename RollbackTaskOf<decltype(&std::remove_cvref_t<TRollback>::operator())>::Type;
        static_assert(Core::IsPairedTask<TTask>);
        if (task.Kind() != TTask::kTaskKind)
        {
            return false;
        }
        rollback(static_cast<const TTask&>(task));
        return true;
    }
};
