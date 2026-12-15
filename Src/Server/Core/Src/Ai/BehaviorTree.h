#pragma once

// 행동 트리 틀. 게임 개념이 없어 몬스터(ZoneServer)와 오프라인 봇(BotServer)이 같이 쓴다.
// 트리는 종류마다 한 벌을 공유하고(상태 없음) 개체마다 다른 값은 문맥(TContext)에 든다.
// 진행 중(Running) 노드를 기억하지 않고 매 틱 뿌리부터 평가한다: 우선순위가 높은 가지(죽음, 어그로)가 언제든 끼어든다.
namespace Core
{
    enum class EBtStatus : uint8_t
    {
        Success,
        Failure,
        Running,
    };

    template <typename TContext>
    using BtNode = std::function<EBtStatus(TContext&)>;

    template <typename TContext, typename... TChildren>
    [[nodiscard]] BtNode<TContext> BtSelector(TChildren&&... children)
    {
        return [nodes = std::array<BtNode<TContext>, sizeof...(TChildren)>{std::forward<TChildren>(children)...}](
                   TContext& context)
        {
            for (const auto& node : nodes)
            {
                if (const auto status = node(context); status != EBtStatus::Failure)
                {
                    return status;
                }
            }
            return EBtStatus::Failure;
        };
    }

    template <typename TContext, typename... TChildren>
    [[nodiscard]] BtNode<TContext> BtSequence(TChildren&&... children)
    {
        return [nodes = std::array<BtNode<TContext>, sizeof...(TChildren)>{std::forward<TChildren>(children)...}](
                   TContext& context)
        {
            for (const auto& node : nodes)
            {
                if (const auto status = node(context); status != EBtStatus::Success)
                {
                    return status;
                }
            }
            return EBtStatus::Success;
        };
    }

    template <typename TContext, typename TPredicate>
    [[nodiscard]] BtNode<TContext> BtCondition(TPredicate&& predicate)
    {
        return [predicate = std::forward<TPredicate>(predicate)](TContext& context)
        {
            return predicate(context) ? EBtStatus::Success : EBtStatus::Failure;
        };
    }
}
