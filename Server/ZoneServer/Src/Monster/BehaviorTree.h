#pragma once

// 최소 행동 트리. 노드는 "문맥을 받아 상태를 돌려주는 함수" 하나이고, 합성 노드는 자식 함수들을 들고 있는
// 람다다. 트리는 종류마다 한 번 만들어 공유하고(상태 없음), 개체마다 다른 값은 문맥(TContext)에 든다.
//
//   Selector  -- 자식을 차례로, 처음으로 Failure 가 아닌 것을 돌려준다("되는 것 하나")
//   Sequence  -- 자식을 차례로, 처음으로 Success 가 아닌 것을 돌려준다("전부 되어야")
//   Condition -- 참/거짓을 Success/Failure 로
//
// Running 은 "이번 틱엔 이걸 하는 중"이다. 다음 틱엔 다시 뿌리부터 평가한다(진행 중 노드를 기억하지 않는다) --
// 그래서 우선순위가 높은 가지(죽음, 어그로)가 언제든 끼어든다.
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
