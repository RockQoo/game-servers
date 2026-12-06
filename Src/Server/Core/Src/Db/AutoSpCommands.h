#pragma once

#include "Server/Core/Src/Db/DbCommand.h"

namespace Core
{
    // AutoSpCommands가 모은 SP 목록을 받아 DB 레인으로 넘기는 쪽이 갖춰야 할 모양.
    // **static Execute 하나**다 -- 어느 레인에서나 부를 수 있어야 하고(객체를 찾아 들고 다니지
    // 않는다), 넘긴 일은 ownerId가 배정한 DB 스레드에서 돈다. 메시지 id·처리기 id처럼 서버마다
    // 다른 것은 그 구현(예: World 의 DbProcessor) 안에만 있다.
    template <typename T>
    concept DbExecutor = requires(const uint64_t ownerId, std::vector<DbCommand> commands,
                                  const bool useTransaction, DbCallback callback)
    {
        { T::Execute(ownerId, std::move(commands), useTransaction, std::move(callback)) } -> std::same_as<void>;
    };

    // SP 커맨드를 모았다가 **스코프를 벗어날 때 한 번에** TExecutor::Execute로 넘기는 RAII 홀더.
    // 서버는 별칭 한 줄로 쓴다: `using AutoSpCommands = Core::AutoSpCommands<DbProcessor>;`
    //
    // **이 클래스가 하는 일은 모으는 것뿐이다.** 커넥션 획득 · 트랜잭션 · 실패 정책 · 콜백은
    // 전부 TExecutor 쪽에 있다 -- 소멸자에 정책을 두면 읽는 사람이 소멸자를 읽어야 알게 된다.
    //
    // **넘길 곳을 템플릿 인자로 받는 이유**: 등록(Init) 단계가 없어 빼먹을 수 없고, 모양이
    // 틀리면 컴파일이 막는다(DbExecutor). 가상 호출도 없다.
    //
    // Zone의 Core::UnitOfWork와 짝을 이룬다 -- 존이 보낸 UnitOfWork 하나가 AutoSpCommands
    // 하나가 되고, 그게 곧 **트랜잭션 하나**다. 여러 UnitOfWork를 모으지 않는다.
    //
    // 같은 ownerId(=playerId)의 작업은 항상 같은 DB 스레드에 배정되므로, UnitOfWork들 사이의
    // 순서는 어피니티가 보장한다. 그래서 순서를 맞추기 위한 별도 장치가 없다.
    //
    // **파생 없이 final인 이유**: 소멸자에서 일을 마무리하는 클래스는 파생되면 위험하다
    // (기반 소멸자에서 가상 함수가 파생 구현으로 불리지 않는다). ZoneUnitOfWork가 같은
    // 이유로 final이다.
    template <DbExecutor TExecutor>
    class AutoSpCommands final
    {
    public:
        // 결과를 받지 않는 경우(UnitOfWork 반영처럼 쓰기만 하는 경로).
        //
        // useTransaction: 쌓인 SP가 여러 개일 때 하나의 트랜잭션으로 묶을지. 읽기/쓰기와는
        //                 무관하다 -- 조회 하나만 보내면서 콜백을 받는 조합도 정상이다.
        AutoSpCommands(const uint64_t ownerId, const bool useTransaction)
            : AutoSpCommands(ownerId, useTransaction, DbCallback{})
        {
        }

        // 결과를 받는 경우. **콜백은 멤버 함수를 그대로 준다**(람다를 받는 길은 막아 두었다).
        //
        //   AutoSpCommands autoSpCommands(clientSessionId, false,
        //       this, &LoginProcessor::OnPlayerSelected, password);
        //
        // 핸들러 시그니처는 `void (여기서 넘긴 인자..., uint64_t ownerId, bool succeeded,
        // const DbResult&)` -- **앞이 호출부가 묶어 보낸 것, 뒤가 DB 레인이 채우는 것**이다.
        // MessageProcessor의 Regist와 같은 모양이라 처리기 코드에서 두 방식이 섞이지 않는다.
        //
        // **묶어 보낼 것은 ownerId로 되찾을 수 없는 것만이다.** 위 예의 password가 그렇다 --
        // 패킷에만 있고 어디에도 저장되지 않는다. 반대로 게이트웨이 세션이나 플레이어 이름은
        // ownerId로 찾으면 나오므로 묶지 않는다.
        //
        // **묶은 인자는 값으로 복사된다.** 콜백은 나중에 DB 레인에서 불리므로 참조를 남기면
        // 그때는 이 스택이 이미 사라진 뒤다. self는 복사하지 않으므로 **처리기보다 오래
        // 사는 콜백은 만들지 않는다**(처리기는 App과 수명이 같아 지금은 늘 만족한다).
        template <typename TSelf, typename TMethod, typename... TArgs>
            requires std::is_invocable_v<TMethod, TSelf*, const std::decay_t<TArgs>&...,
                                         const uint64_t, const bool, const DbResult&>
        AutoSpCommands(const uint64_t ownerId, const bool useTransaction,
                       TSelf* const self, const TMethod method, TArgs&&... args)
            : AutoSpCommands(ownerId, useTransaction,
                  [self, method, ...bound = std::forward<TArgs>(args)]
                  (const uint64_t callbackOwnerId, const bool succeeded, const DbResult& dbResult)
                  {
                      std::invoke(method, self, bound..., callbackOwnerId, succeeded, dbResult);
                  })
        {
        }

        // 소멸자에서 던지지 않는 것이 이 클래스의 계약이다 -- 예외가 스택 되감기 중에 나가면
        // std::terminate로 프로세스가 죽는다. 여기서는 넘기기만 하고, 실행과 실패 처리는
        // TExecutor가 DB 레인에서 한다.
        ~AutoSpCommands()
        {
            TExecutor::Execute(_ownerId, std::move(_commands), _useTransaction, std::move(_callback));
        }

        AutoSpCommands(const AutoSpCommands&) = delete;
        AutoSpCommands& operator=(const AutoSpCommands&) = delete;

        void Add(DbCommand command) { _commands.push_back(std::move(command)); }

        [[nodiscard]] bool Empty() const noexcept { return _commands.empty(); }

    private:
        // 실제 생성자. **private인 것이 의도다** -- 여기가 열려 있으면 호출부가 다시 람다를
        // 넘기게 되고, 그러면 DB 결과를 받는 코드가 호출부 한가운데에 끼어 읽는 흐름이 끊긴다.
        AutoSpCommands(const uint64_t ownerId, const bool useTransaction, DbCallback callback)
            : _ownerId(ownerId)
            , _useTransaction(useTransaction)
            , _callback(std::move(callback))
        {
        }

        const uint64_t _ownerId;
        const bool _useTransaction;
        DbCallback _callback;
        std::vector<DbCommand> _commands;
    };
}
