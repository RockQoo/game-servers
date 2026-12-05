#pragma once

namespace Core
{
    inline constexpr int32_t kMaxLockDepth = 32;

    // 스레드 하나가 "지금 재진입 중인" RwLocked 잠금 목록. thread_local이라 스레드마다 독립
    // 이며, 스코프 진입/이탈(RAII)과 함께 스택처럼 push/pop된다. 이 스택 덕분에:
    //   - 같은 스레드가 이미 잠근 mutex를 다시 요청하면(재귀 호출 등) 실제로 다시 잠그지
    //     않고 스킵한다(그러지 않으면 shared_mutex는 재귀 lock_shared/lock에서 자기 자신과
    //     데드락난다).
    //   - 이미 unique(쓰기)로 갖고 있는 상태에서 shared(읽기)를 요청하면 스킵(이미 배타적
    //     접근 중이라 읽기는 항상 안전).
    //   - 반대로 이미 shared로 갖고 있는데 unique로 "승급"을 요청하면, 다른 스레드의
    //     shared_lock과 얽혀 데드락으로 이어질 수 있어 즉시 크래시시킨다(버그를 조용히
    //     넘기지 않고 바로 드러내기 위함).
    // 최대 32단계까지 추적하며, 이 프로젝트 규모에서 그 이상 중첩되는 경우는 없다고 가정한다.
    class RecursionGuard
    {
    public:
        // 반환값이 nullptr이면 "이미 이 스레드가 잠근 mutex라 실제로 잠그지 않았다"는 뜻이다
        // -- 짝이 되는 UnlockShared/UnlockUnique도 nullptr을 받으면 아무 것도 안 하므로
        // 호출 쪽은 그냥 반환값을 그대로 들고 있다가 넘기기만 하면 된다.
        [[nodiscard]] std::shared_mutex* LockShared(std::shared_mutex& mutex)
        {
            for (int32_t i = _topIndex; i >= 0; --i)
            {
                if (_stack.at(i).mutex == &mutex)
                {
                    return nullptr;
                }
            }

            mutex.lock_shared();
            _stack.at(++_topIndex) = Entry{&mutex, false};
            return &mutex;
        }

        [[nodiscard]] std::shared_mutex* LockUnique(std::shared_mutex& mutex)
        {
            for (int32_t i = _topIndex; i >= 0; --i)
            {
                if (_stack.at(i).mutex != &mutex)
                {
                    continue;
                }

                if (_stack.at(i).uniqueLocked)
                {
                    return nullptr;
                }

                // 이 헤더는 여러 프로젝트(Core/ZoneServer/...)에서 include되고, 프로젝트마다
                // 자기 ELogCategory를 따로 정의한다 -- 전부가 공통으로
                // 갖는 General 카테고리로 남겨야 어디서 include되든 컴파일된다.
                LOG.Error(ELogCategory::General, "RwLocked 재진입 중 shared -> unique 승급 시도(금지됨)");
                std::abort();
            }

            mutex.lock();
            _stack.at(++_topIndex) = Entry{&mutex, true};
            return &mutex;
        }

        void UnlockShared(std::shared_mutex* mutex)
        {
            if (!mutex)
            {
                return;
            }
            mutex->unlock_shared();
            --_topIndex;
        }

        void UnlockUnique(std::shared_mutex* mutex)
        {
            if (!mutex)
            {
                return;
            }
            mutex->unlock();
            --_topIndex;
        }

    private:
        struct Entry
        {
            std::shared_mutex* mutex{};
            bool uniqueLocked{};
        };

        std::array<Entry, kMaxLockDepth> _stack{};
        int32_t _topIndex{-1};
    };

    inline thread_local RecursionGuard t_recursionGuard;

    // **어피니티로 못 막는 자리에서만** 쓰는 읽기/쓰기 락 래퍼. 레인 전용 상태는 다른
    // 스레드가 애초에 안 건드리므로 이 클래스가 필요 없다 -- 그 불변식이 깨지는 자리
    // (예: 유지보수 타이머가 존 상태를 직접 만지는 경우)에서만 쓴다.
    //
    //   ref->Foo()          읽기(shared_lock). 흔한 쪽이라 기본 문법을 배정했다
    //   ref.WLock()->Foo()  쓰기(unique_lock). 임시 프록시라 그 호출이 끝나면 바로 풀린다
    //
    // **잠금은 한 줄이 기본이다.** 같은 객체의 여러 단계(조회한 결과로 바로 삭제, 확인 후 변경)는
    // T 에 묶음 함수로 만들어 `ref.WLock()->TryX()` 한 줄로 부른다 -- 잠금 범위가 그 함수 안에 고정되고
    // 그 안에서 다른 객체를 잠글 일이 없다. 프록시를 변수로 받는 것(`auto writer = ref.WLock();`)은
    // **두 객체에 걸친 원자 처리**(이 객체를 쥔 채 다른 객체에 넣기)에서만 쓰고 그 자리에 이유를 단다.
    // RLock()은 WLock()과 짝을 맞춘 이름이다(읽기는 보통 `ref->Foo()`).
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
            [[nodiscard]] const T& operator*() const noexcept { return _value; }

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
            [[nodiscard]] T& operator*() const noexcept { return _value; }

        private:
            T& _value;
            std::shared_mutex* _lockedMutex;
        };

        [[nodiscard]] ReadLock operator->() const { return ReadLock(_value, _mutex); }

        // 프록시는 복사도 이동도 막아뒀지만, C++17의 보장된 복사 생략 덕분에 값으로 반환해도
        // `ref.WLock()->Foo()`처럼 한 식 안에서 쓸 수 있다. 변수로 받는 것도 컴파일되지만 두 객체에 걸친
        // 원자 처리에서만 쓴다(위 클래스 주석).
        [[nodiscard]] ReadLock RLock() const { return ReadLock(_value, _mutex); }
        [[nodiscard]] WriteLock WLock() { return WriteLock(_value, _mutex); }

    private:
        mutable std::shared_mutex _mutex;
        T _value;
    };
}
