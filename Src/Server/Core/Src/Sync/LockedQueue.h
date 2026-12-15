#pragma once

namespace Core
{
    // 여러 스레드가 넣고 한 스레드가 한 번에 통째로 꺼내는 통(틱마다 모아 처리하는 대기줄).
    // TakeAll 은 빈 vector 와 맞바꾸므로 꺼낸 뒤 통은 용량 없이 다시 시작한다.
    template <typename T>
    class LockedQueue final
    {
    public:
        template <typename... TArgs>
        void Push(TArgs&&... args)
        {
            std::scoped_lock lock(_mutex);
            _items.emplace_back(std::forward<TArgs>(args)...);
        }

        [[nodiscard]] std::vector<T> TakeAll()
        {
            std::vector<T> takenItems;

            std::scoped_lock lock(_mutex);
            takenItems.swap(_items);

            return takenItems;
        }

    private:
        std::mutex _mutex;
        std::vector<T> _items;
    };
}
