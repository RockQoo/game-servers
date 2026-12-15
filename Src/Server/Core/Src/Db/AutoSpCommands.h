#pragma once

#include "Server/Core/Src/Db/DbCommand.h"

namespace Core
{
    // static Execute 하나: 어느 레인에서나 부를 수 있어야 하고(객체를 들고 다니지 않음),
    // 넘긴 일은 ownerId 가 배정한 DB 스레드에서 돈다.
    template <typename T>
    concept DbExecutor = requires(const uint64_t ownerId, std::vector<DbCommand> commands,
                                  const bool shouldUseTransaction, DbCallback callback)
    {
        { T::Execute(ownerId, std::move(commands), shouldUseTransaction, std::move(callback)) } -> std::same_as<void>;
    };

    // SP 를 모았다가 스코프를 벗어날 때 한 번에 넘기는 RAII 홀더. 모으기만 하고 트랜잭션·실패 정책·콜백은
    // TExecutor 몫이다. 객체 하나 = 넘김 한 번(shouldUseTransaction 이면 트랜잭션 하나).
    // 객체 사이 순서는 같은 ownerId = 같은 DB 스레드(어피니티)가 보장한다.
    // final: 소멸자에서 일을 마무리하므로 파생되면 위험하다.
    template <DbExecutor TExecutor>
    class AutoSpCommands final
    {
    public:
        AutoSpCommands(const uint64_t ownerId, const bool shouldUseTransaction)
            : AutoSpCommands(ownerId, shouldUseTransaction, DbCallback{})
        {
        }

        // 묶은 인자는 값으로 복사된다: 콜백은 나중에 DB 레인에서 불려 참조면 스택이 사라진 뒤다.
        // 전제: self 는 복사하지 않으므로 처리기보다 오래 사는 콜백은 만들지 않는다.
        template <typename TSelf, typename TMethod, typename... TArgs>
            requires std::is_invocable_v<TMethod, TSelf*, const std::decay_t<TArgs>&...,
                                         const uint64_t, const bool, const DbResult&>
        AutoSpCommands(const uint64_t ownerId, const bool shouldUseTransaction,
                       TSelf* const self, const TMethod method, TArgs&&... args)
            : AutoSpCommands(ownerId, shouldUseTransaction,
                  [self, method, ...bound = std::forward<TArgs>(args)]
                  (const uint64_t callbackOwnerId, const bool isSuccess, const DbResult& resultSets)
                  {
                      std::invoke(method, self, bound..., callbackOwnerId, isSuccess, resultSets);
                  })
        {
        }

        // 소멸자에서 던지지 않는다(되감기 중 예외는 terminate) -- 실행·실패 처리는 TExecutor 가 DB 레인에서.
        ~AutoSpCommands()
        {
            TExecutor::Execute(_ownerId, std::move(_commands), _shouldUseTransaction, std::move(_callback));
        }

        AutoSpCommands(const AutoSpCommands&) = delete;
        AutoSpCommands& operator=(const AutoSpCommands&) = delete;

        void Add(DbCommand command) { _commands.push_back(std::move(command)); }

        [[nodiscard]] bool IsEmpty() const noexcept { return _commands.empty(); }

    private:
        // 일부러 private: 열면 호출부가 람다를 넘겨 DB 결과 코드가 호출부 한가운데에 끼어든다.
        AutoSpCommands(const uint64_t ownerId, const bool shouldUseTransaction, DbCallback callback)
            : _ownerId(ownerId)
            , _shouldUseTransaction(shouldUseTransaction)
            , _callback(std::move(callback))
        {
        }

        const uint64_t _ownerId;
        const bool _shouldUseTransaction;
        DbCallback _callback;
        std::vector<DbCommand> _commands;
    };
}
