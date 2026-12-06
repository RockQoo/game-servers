#include "pch.h"
#include "Player/BagModel.h"

#include "Server/Common/Src/TaskKind.h"

#include "Server/Core/Src/Base/RUID.h"
#include "Server/Core/Src/Task/UnitOfWork.h"
#include "Server/Common/Src/ContentLimit.h"

namespace
{
    [[nodiscard]] bool IsKnownItemType(const EItemType itemType) noexcept
    {
        switch (itemType)
        {
        case EItemType::Feather:
        case EItemType::Fur:
        case EItemType::Claw:
            return true;
        default:
            return false;
        }
    }
}

BagModel::BagModel(std::vector<Common::ItemInfo>&& initial)
    : _stacks(std::move(initial))
{
}

EErrorCode BagModel::AddItem(const EItemType itemType, const int32_t count, Core::UnitOfWork& unitOfWork)
{
    if (!IsKnownItemType(itemType))
    {
        return EErrorCode::UnknownItemType;
    }
    if (count < 1)
    {
        return EErrorCode::InvalidItemCount;
    }

    // **먼저 다 들어가는지 센다.** 덜 찬 묶음의 빈자리를 쓰고, 남는 것을 새 묶음 몇 개로 나눌지 계산한다.
    int64_t room = 0;
    for (const auto& stack : _stacks)
    {
        if (stack.itemType == itemType)
        {
            room += Common::kMaxItemStack - stack.count;
        }
    }
    const int64_t overflow = std::max<int64_t>(count - room, 0);
    const auto newStacks = static_cast<size_t>((overflow + Common::kMaxItemStack - 1) / Common::kMaxItemStack);
    if (_stacks.size() + newStacks > Common::kMaxBagSlots)
    {
        return EErrorCode::BagFull;
    }

    // 덜 찬 묶음부터 채운다. 바꾼 뒤에 기록한다(불변 규칙) -- 태스크 목록이 곧 실제로 일어난 변경이다.
    int32_t left = count;
    for (auto& stack : _stacks)
    {
        if (left == 0)
        {
            break;
        }
        if (stack.itemType != itemType || stack.count >= Common::kMaxItemStack)
        {
            continue;
        }

        const int32_t prevCount = stack.count;
        const int32_t put = std::min(left, Common::kMaxItemStack - prevCount);
        stack.count += put;
        left -= put;
        unitOfWork.AddTask<Common::ItemCountTask>(stack, Common::ItemInfo{stack.itemId, itemType, prevCount});
    }

    // 남은 것은 새 묶음으로. **itemId 는 여기서만 발급한다.**
    while (left > 0)
    {
        const int32_t put = std::min(left, Common::kMaxItemStack);
        const Common::ItemInfo stack{Common::ItemId{Core::Ruid::Create()}, itemType, put};
        _stacks.push_back(stack);
        left -= put;
        unitOfWork.AddTask<Common::ItemAddTask>(stack, Common::ItemInfo::kEmpty);
    }

    return EErrorCode::Success;
}

EErrorCode BagModel::RemoveStack(const Common::ItemId itemId, Core::UnitOfWork& /*unitOfWork*/)
{
    // 롤백 전용이라 태스크를 남기지 않는다(남겨도 받은 통이 버린다). 되돌리는 길에 새 검증을 넣지 않는다.
    const auto erased = std::erase_if(_stacks, [itemId](const Common::ItemInfo& stack) { return stack.itemId == itemId; });
    return erased > 0 ? EErrorCode::Success : EErrorCode::ItemNotFound;
}

EErrorCode BagModel::SetCount(const Common::ItemId itemId, const int32_t count, Core::UnitOfWork& /*unitOfWork*/)
{
    const auto it = std::ranges::find(_stacks, itemId, &Common::ItemInfo::itemId);
    if (it == _stacks.end())
    {
        return EErrorCode::ItemNotFound;
    }
    it->count = count;
    return EErrorCode::Success;
}

int64_t BagModel::CountOf(const EItemType itemType) const noexcept
{
    int64_t total = 0;
    for (const auto& stack : _stacks)
    {
        if (stack.itemType == itemType)
        {
            total += stack.count;
        }
    }
    return total;
}

const Common::ItemInfo* BagModel::Find(const Common::ItemId itemId) const
{
    const auto it = std::ranges::find(_stacks, itemId, &Common::ItemInfo::itemId);
    return it == _stacks.end() ? nullptr : &*it;
}

std::vector<Common::ItemInfo> BagModel::Snapshot() const
{
    return _stacks;
}
