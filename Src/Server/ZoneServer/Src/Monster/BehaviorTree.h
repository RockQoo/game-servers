#pragma once

// 트리는 종류마다 한 벌을 공유하고(상태 없음) 개체마다 다른 값은 문맥(TContext)에 든다.
// 진행 중(Running) 노드를 기억하지 않고 매 틱 뿌리부터 평가한다: 우선순위가 높은 가지(죽음, 어그로)가 언제든 끼어든다.
namespace Bt
{
    enum class EStatus : uint8_t
    {
        Success,
        Failure,
        Running,
    };

    template <typename TContext>
    using Node = std::function<EStatus(TContext&)>;

    template <typename TContext, typename... TChildren>
    [[nodiscard]] Node<TContext> Selector(TChildren&&... children)
    {
        return [nodes = std::array<Node<TContext>, sizeof...(TChildren)>{std::forward<TChildren>(children)...}](
                   TContext& context)
        {
            for (const auto& node : nodes)
            {
                if (const auto status = node(context); status != EStatus::Failure)
                {
                    return status;
                }
            }
            return EStatus::Failure;
        };
    }

    template <typename TContext, typename... TChildren>
    [[nodiscard]] Node<TContext> Sequence(TChildren&&... children)
    {
        return [nodes = std::array<Node<TContext>, sizeof...(TChildren)>{std::forward<TChildren>(children)...}](
                   TContext& context)
        {
            for (const auto& node : nodes)
            {
                if (const auto status = node(context); status != EStatus::Success)
                {
                    return status;
                }
            }
            return EStatus::Success;
        };
    }

    template <typename TContext, typename TPredicate>
    [[nodiscard]] Node<TContext> Condition(TPredicate&& predicate)
    {
        return [predicate = std::forward<TPredicate>(predicate)](TContext& context)
        {
            return predicate(context) ? EStatus::Success : EStatus::Failure;
        };
    }
}
