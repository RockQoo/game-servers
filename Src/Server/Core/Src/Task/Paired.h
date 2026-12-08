#pragma once

#include <utility>

namespace Core
{
    // New(성공 시 내보낼 값)와 Prev(실패 시 되돌릴 값)를 항상 짝으로 든다: 한쪽만 들고 역연산으로 추측하면
    // 상한·하한에 걸려 요청한 양과 실제 바뀐 양이 다를 때 틀린다. 이전 상태가 없으면 Prev 에 빈 값("없었다"도 상태).
    template <typename T>
    class Paired
    {
    public:
        Paired(T newValue, T prevValue)
            : _new(std::move(newValue))
            , _prev(std::move(prevValue))
        {
        }

        [[nodiscard]] const T& New() const noexcept { return _new; }
        [[nodiscard]] const T& Prev() const noexcept { return _prev; }

        // 꺼낸 뒤의 짝은 쓰지 않는다(rvalue 에서만).
        [[nodiscard]] T TakeNew() && { return std::move(_new); }

    private:
        T _new;
        T _prev;
    };
}
