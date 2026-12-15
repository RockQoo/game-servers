#pragma once

namespace Core
{
    inline constexpr int32_t kMaxLockDepth = 32;

    // 이 스레드가 쥔 RwLocked 잠금 스택. 같은 mutex 재진입은 다시 잠그지 않는다(shared_mutex 는 재귀 잠금에서 자기와 데드락).
    // unique 를 쥔 채 shared 요청은 건너뛰고, shared 를 쥔 채 unique 승급은 다른 스레드와 데드락이 나므로 즉시 abort 한다.
    // 전제: 중첩은 kMaxLockDepth(32) 이하.
    class RecursionGuard
    {
    public:
        // nullptr = 이미 쥔 mutex 라 잠그지 않았다. 그대로 Unlock* 에 넘기면 아무것도 안 한다.
        [[nodiscard]] std::shared_mutex* LockShared(std::shared_mutex& mutex)
        {
            for (int32_t i = _topIndex; i >= 0; --i)
            {
                if (_heldLocks.at(i).mutex == &mutex)
                {
                    return nullptr;
                }
            }

            AbortIfFull();
            mutex.lock_shared();
            _heldLocks[++_topIndex] = Entry{&mutex, false};
            return &mutex;
        }

        [[nodiscard]] std::shared_mutex* LockUnique(std::shared_mutex& mutex)
        {
            for (int32_t i = _topIndex; i >= 0; --i)
            {
                if (_heldLocks.at(i).mutex != &mutex)
                {
                    continue;
                }

                if (_heldLocks.at(i).isUniqueLocked)
                {
                    return nullptr;
                }

                // 프로젝트마다 ELogCategory 가 달라 모두에 있는 General 만 써야 어디서든 컴파일된다.
                LOG.Error(ELogCategory::General, "RwLocked 재진입 중 shared -> unique 승급 시도(금지됨)");
                std::abort();
            }

            AbortIfFull();
            mutex.lock();
            _heldLocks[++_topIndex] = Entry{&mutex, true};
            return &mutex;
        }

        void UnlockShared(std::shared_mutex* mutex)
        {
            if (!mutex)
            {
                return;
            }
            mutex->unlock_shared();
            Pop(mutex);
        }

        void UnlockUnique(std::shared_mutex* mutex)
        {
            if (!mutex)
            {
                return;
            }
            mutex->unlock();
            Pop(mutex);
        }

    private:
        // 잠그기 전에 본다: 잠근 뒤 넘치면 던지는 사이 그 mutex 가 잠긴 채 남는다. 한도를 넘는 중첩은 설계 위반이라 멈춘다.
        void AbortIfFull() const
        {
            if (_topIndex + 1 >= kMaxLockDepth)
            {
                LOG.Error(ELogCategory::General, "RwLocked 중첩이 한도(kMaxLockDepth)를 넘음");
                std::abort();
            }
        }

        // 잡은 순서와 다르게 풀 수 있다(optional·힙에 둔 잠금). 맨 위만 내리면 풀린 칸이 남아 다음 잠금이 "이미 쥠"으로 건너뛴다.
        void Pop(const std::shared_mutex* const mutex)
        {
            for (int32_t i = _topIndex; i >= 0; --i)
            {
                if (_heldLocks[i].mutex != mutex)
                {
                    continue;
                }
                std::shift_left(_heldLocks.begin() + i, _heldLocks.begin() + _topIndex + 1, 1);
                _heldLocks[_topIndex--] = Entry{};
                return;
            }
            LOG.Error(ELogCategory::General, "RwLocked 가 쥐지 않은 잠금을 풀려 함");
            std::abort();
        }

        struct Entry
        {
            std::shared_mutex* mutex{};
            bool isUniqueLocked{};
        };

        std::array<Entry, kMaxLockDepth> _heldLocks{};
        int32_t _topIndex{-1};
    };

    inline thread_local RecursionGuard t_recursionGuard;

    // 레인 어피니티로 못 막는 자리(여러 레인이 만지는 상태)에서만 쓴다. `ref->Foo()` 읽기, `ref.WLock()->Foo()` 쓰기 -- 그 식이 끝나면 풀린다.
    // 잠금은 한 줄이 기본: 여러 단계는 T 에 묶음 함수로 만들어 한 줄로 부른다. 프록시를 변수로 받는 것은 두 객체에 걸친 원자 처리에서만(이유 주석).
    // 함정: 한 식에 서로 다른 객체 잠금 둘(`a->F(b->G())`)은 데드락 패턴이다. 자세히: Docs/rwlock-read-deadlock.html
    template <typename T>
    class RwLocked
    {
    public:
        template <typename... Args>
        explicit RwLocked(Args&&... args)
            : _mutex()
            , _value(std::forward<Args>(args)...)
        {
        }

        class ReadLock
        {
        public:
            ReadLock(const T& value, std::shared_mutex& mutex)
                : _value(value)
                , _lockedMutex(t_recursionGuard.LockShared(mutex))
            {
            }

            ReadLock(const ReadLock&) = delete;
            ReadLock& operator=(const ReadLock&) = delete;
            ReadLock(ReadLock&&) = delete;
            ReadLock& operator=(ReadLock&&) = delete;

            ~ReadLock() { t_recursionGuard.UnlockShared(_lockedMutex); }

            [[nodiscard]] const T* operator->() const noexcept { return &_value; }

        private:
            const T& _value;
            std::shared_mutex* _lockedMutex;
        };

        class WriteLock
        {
        public:
            WriteLock(T& value, std::shared_mutex& mutex)
                : _value(value)
                , _lockedMutex(t_recursionGuard.LockUnique(mutex))
            {
            }

            WriteLock(const WriteLock&) = delete;
            WriteLock& operator=(const WriteLock&) = delete;
            WriteLock(WriteLock&&) = delete;
            WriteLock& operator=(WriteLock&&) = delete;

            ~WriteLock() { t_recursionGuard.UnlockUnique(_lockedMutex); }

            [[nodiscard]] T* operator->() const noexcept { return &_value; }

        private:
            T& _value;
            std::shared_mutex* _lockedMutex;
        };

        [[nodiscard]] ReadLock operator->() const { return ReadLock(_value, _mutex); }

        // 프록시는 복사·이동이 막혀 있어도 보장된 복사 생략으로 값 반환이 된다.
        [[nodiscard]] ReadLock RLock() const { return ReadLock(_value, _mutex); }
        [[nodiscard]] WriteLock WLock() { return WriteLock(_value, _mutex); }

    private:
        mutable std::shared_mutex _mutex;
        T _value;
    };
}
