#pragma once

#include <utility>

namespace Core
{
    // 태스크가 들고 있는 값 하나. **New와 Prev를 항상 짝으로 갖는다.**
    //
    // **왜 짝이어야 하는가**: 태스크는 "메모리에 무엇을 적용했는가"의 기록이고, 그 기록으로
    // 두 가지를 해야 한다 --
    //   New  -> 성공 시 바깥(저장소, 구독자)으로 내보낸다. 최신 값이다.
    //   Prev -> 실패 시 되돌린다. 변경 직전의 값이다.
    // 한쪽만 들고 있으면 나머지 하나를 역연산으로 추측해야 하는데, 그건 상한/하한에 걸려
    // 요청한 양과 실제 바뀐 양이 다를 때 틀린다. 값을 둘 다 들고 있으면 그런 경우가 없다.
    //
    // 이전 상태가 없는 변경(우편 추가 등)은 **Prev에 빈 값을 넣는다** -- "없었다"도 상태다.
    //
    // 만드는 길은 생성자 하나(둘 다 받는다)이고 만든 뒤에는 바꾸지 않는다 -- 짝을 빠뜨리거나 한쪽만 고칠 수 없다.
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

        // 다 쓴 짝에서 New 를 꺼내 옮긴다(rvalue 에서만: `std::move(paired).TakeNew()`). 읽은 값을 캐시에 넣을 때 복사를 피한다.
        // 짝을 바꾸는 길이 아니다 -- 꺼낸 뒤의 짝은 쓰지 않는다.
        [[nodiscard]] T TakeNew() && { return std::move(_new); }

    private:
        T _new;
        T _prev;
    };
}
