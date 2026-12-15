#include "pch.h"
#include "Player/BagModel.h"

#include "Server/Common/Src/TaskKind.h"

#include "Server/Core/Src/Base/RUID.h"
#include "Server/Core/Src/Task/UnitOfWork.h"
#include "Server/Common/Src/ContentLimit.h"

BagModel::BagModel(std::vector<Common::ItemInfo>&& initialItems)
    : _stacks(std::move(initialItems))
{
}

EErrorCode BagModel::AddItem(const Common::ItemTemplateId templateId, const int32_t count, const int32_t maxStack,
                             Core::UnitOfWork& unitOfWork)
{
    if (templateId == Common::kNoItem)
    {
        return EErrorCode::UnknownItemType;
    }
    if (count < 1 || maxStack < 1)
    {
        return EErrorCode::InvalidItemCount;
    }

    // 먼저 다 들어가는지 센다: 반쯤 넣고 실패하면 롤백할 일이 생긴다.
    int64_t room = 0;
    for (const auto& stack : _stacks)
    {
        if (stack.templateId == templateId)
        {
            room += std::max(maxStack - stack.count, 0);
        }
    }
    const int64_t overflow = std::max<int64_t>(count - room, 0);
    const auto newStacks = static_cast<size_t>((overflow + maxStack - 1) / maxStack);
    if (_stacks.size() + newStacks > Common::kMaxBagSlots)
    {
        return EErrorCode::BagFull;
    }

    // 바꾼 뒤에 기록한다(불변 규칙): 태스크 목록이 곧 실제로 일어난 변경이다.
    int32_t left = count;
    for (auto& stack : _stacks)
    {
        if (left == 0)
        {
            break;
        }
        if (stack.templateId != templateId || stack.count >= maxStack)
        {
            continue;
        }

        const int32_t prevCount = stack.count;
        const int32_t put = std::min(left, maxStack - prevCount);
        stack.count += put;
        left -= put;
        unitOfWork.AddTask<Common::ItemCountTask>(stack, Common::ItemInfo{stack.itemId, templateId, prevCount});
    }

    // itemId 는 여기서만 발급한다.
    while (left > 0)
    {
        const int32_t put = std::min(left, maxStack);
        const Common::ItemInfo stack{Common::ItemId{Core::Ruid::Create()}, templateId, put};
        _stacks.push_back(stack);
        left -= put;
        unitOfWork.AddTask<Common::ItemAddTask>(stack, Common::ItemInfo::kEmpty);
    }

    return EErrorCode::Success;
}

EErrorCode BagModel::RemoveCount(const Common::ItemId itemId, const int32_t count, Core::UnitOfWork& unitOfWork)
{
    const auto it = std::ranges::find(_stacks, itemId, &Common::ItemInfo::itemId);
    if (it == _stacks.end())
    {
        return EErrorCode::ItemNotFound;
    }
    if (count < 1 || count > it->count)
    {
        return EErrorCode::InvalidItemCount;
    }

    const auto prev = *it;
    if (count < prev.count)
    {
        it->count -= count;
        unitOfWork.AddTask<Common::ItemCountTask>(*it, prev);
        return EErrorCode::Success;
    }
    _stacks.erase(it);
    unitOfWork.AddTask<Common::ItemDelTask>(Common::ItemInfo::kEmpty, prev);
    return EErrorCode::Success;
}

void BagModel::RestoreStack(const Common::ItemInfo& stack, Core::UnitOfWork& /*unitOfWork*/)
{
    _stacks.push_back(stack);
}

EErrorCode BagModel::RemoveStack(const Common::ItemId itemId, Core::UnitOfWork& /*unitOfWork*/)
{
    // 롤백 전용이라 태스크를 남기지 않고 새 검증도 넣지 않는다(되돌리기가 실패하면 안 된다).
    const auto erased = std::erase_if(_stacks, [itemId](const Common::ItemInfo& stack)
    {
        return stack.itemId == itemId;
    });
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

int64_t BagModel::CountOf(const Common::ItemTemplateId templateId) const noexcept
{
    int64_t total = 0;
    for (const auto& stack : _stacks)
    {
        if (stack.templateId == templateId)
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
