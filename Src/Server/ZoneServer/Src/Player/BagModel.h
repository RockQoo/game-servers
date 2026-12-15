#pragma once

#include "Player/PlayerModel.h"

#include "Server/Common/Gen/Error.h"
#include "Server/Common/Src/ItemInfo.h"

namespace Core
{
    class UnitOfWork;
}

// itemId 는 묶음이 처음 생길 때만 발급한다(ItemAddTask). 덜 찬 묶음에 더하면 개수만 바뀐다(ItemCountTask) -- 줍는 횟수만큼 id 가 늘지 않는다.
// 잠그지 않는다: 그 사람 BASIC 레인만 만진다. 다른 레인의 일이 붙으면 kIsLocked 를 적는다.
class BagModel
{
public:
    static constexpr EPlayerModel kSlot = EPlayerModel::Bag;

    // 시작 상태는 생성자로만 받는다(AddItem 이면 도로 DB 에 쓰고 "주웠다"고 알린다).
    explicit BagModel(std::vector<Common::ItemInfo>&& initialItems);

    // 실패하면 아무것도 바꾸지 않는다: 칸이 모자라는지 먼저 센 뒤 바꾼다. maxStack = 묶음 상한(PlayerBag::StackLimitOf -- 묶이지 않는 아이템은 1).
    // 표(items.csv)에 있는 번호인지는 부르는 쪽이 본다(PlayerBag::AddItem): 모델은 표를 모른다.
    [[nodiscard]] EErrorCode AddItem(const Common::ItemTemplateId templateId, const int32_t count,
                                     const int32_t maxStack, Core::UnitOfWork& unitOfWork);

    // 묶음 하나에서 count 개를 뺀다(1 ~ 가진 수). 남으면 ItemCountTask, 0 이 되면 묶음을 지우고 ItemDelTask(Prev = 지운 묶음).
    // 실패하면 아무것도 바꾸지 않는다.
    [[nodiscard]] EErrorCode RemoveCount(const Common::ItemId itemId, const int32_t count,
                                         Core::UnitOfWork& unitOfWork);

    // ── 롤백 전용 ── 태스크는 받은 통(RollbackUnitOfWork)이 버린다.

    // ItemDel 되돌리기: 지운 묶음을 itemId 그대로 되살린다(칸 순서는 끝으로 간다 -- 순서는 저장하지 않는 값이다).
    void RestoreStack(const Common::ItemInfo& stack, Core::UnitOfWork& unitOfWork);

    [[nodiscard]] EErrorCode RemoveStack(const Common::ItemId itemId, Core::UnitOfWork& unitOfWork);

    [[nodiscard]] EErrorCode SetCount(const Common::ItemId itemId, const int32_t count, Core::UnitOfWork& unitOfWork);

    // ── 조회 ──

    [[nodiscard]] size_t GetStackCount() const noexcept { return _stacks.size(); }

    [[nodiscard]] int64_t CountOf(const Common::ItemTemplateId templateId) const noexcept;

    [[nodiscard]] const Common::ItemInfo* Find(const Common::ItemId itemId) const;

    [[nodiscard]] std::vector<Common::ItemInfo> Snapshot() const;

private:
    // 넣는 순서를 지키려고 벡터다(칸이 kMaxBagSlots 20개라 선형 탐색으로 충분하다).
    std::vector<Common::ItemInfo> _stacks;
};
