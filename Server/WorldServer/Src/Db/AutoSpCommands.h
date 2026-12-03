#pragma once

#include "Server/Core/Src/Db/DbCommand.h"
#include "Processor/DbProcessor.h"

// SP 커맨드를 모았다가 **스코프를 벗어날 때 한 번에** DbProcessor로 넘기는 RAII 홀더.
//
// **이 클래스가 하는 일은 모으는 것뿐이다.** 커넥션 획득 · 트랜잭션 · 실패 정책 · 콜백은
// 전부 DbProcessor::Execute에 있다 -- 소멸자에 정책을 두면 읽는 사람이 소멸자를 읽어야
// 알게 된다.
//
// Zone의 Core::UnitOfWork와 같은 모양이고, 실제로 짝을 이룬다 -- 존이 보낸 UnitOfWork
// 하나가 여기 AutoSpCommands 하나가 되고, 그게 곧 **트랜잭션 하나**다. 여러 UnitOfWork를
// 모으지 않는다.
//
// 같은 ownerId(=playerId)의 작업은 항상 같은 DB 스레드에 배정되므로, UnitOfWork들 사이의
// 순서는 어피니티가 보장한다. 그래서 순서를 맞추기 위한 별도 장치가 없다.
//
// **파생 없이 final인 이유**: 소멸자에서 일을 마무리하는 클래스는 파생되면 위험하다
// (기반 소멸자에서 가상 함수가 파생 구현으로 불리지 않는다). ZoneUnitOfWork가 같은
// 이유로 final이다.
class AutoSpCommands final
{
public:
    // 결과를 받지 않는 경우(UnitOfWork 반영처럼 쓰기만 하는 경로).
    //
    // useTransaction: 쌓인 SP가 여러 개일 때 하나의 트랜잭션으로 묶을지. 읽기/쓰기와는
    //                 무관하다 -- 조회 하나만 보내면서 콜백을 받는 조합도 정상이다.
    AutoSpCommands(const uint64_t ownerId, const bool useTransaction);

    // 결과를 받는 경우. **콜백은 멤버 함수를 그대로 준다**(람다를 받는 길은 막아 두었다).
    //
    //   AutoSpCommands autoSpCommands(clientSessionId, false,
    //       this, &LoginProcessor::OnPlayerSelected, password);
    //
    // 핸들러 시그니처는 `void (여기서 넘긴 인자..., uint64_t ownerId, bool succeeded,
    // const DbResult&)` -- **앞이 호출부가 묶어 보낸 것, 뒤가 DB 레인이 채우는 것**이다.
    // Core::MessageProcessor의 Regist와 같은 모양이라 처리기 코드에서 두 방식이
    // 섞이지 않는다.
    //
    // **묶어 보낼 것은 ownerId로 되찾을 수 없는 것만이다.** 위 예의 password가 그렇다 --
    // 패킷에만 있고 어디에도 저장되지 않는다. 반대로 게이트웨이 세션이나 플레이어 이름은
    // ownerId로 PlayerManager를 찾으면 나오므로 묶지 않는다.
    //
    // **묶은 인자는 값으로 복사된다.** 콜백은 나중에 DB 레인에서 불리므로 참조를 남기면
    // 그때는 이 스택이 이미 사라진 뒤다. self는 복사하지 않으므로 **프로세서보다 오래
    // 사는 콜백은 만들지 않는다**(프로세서는 App과 수명이 같아 지금은 늘 만족한다).
    template <typename TSelf, typename TMethod, typename... TArgs>
        requires std::is_invocable_v<TMethod, TSelf*, const std::decay_t<TArgs>&...,
                                     const uint64_t, const bool, const Core::DbResult&>
    AutoSpCommands(const uint64_t ownerId, const bool useTransaction,
                   TSelf* const self, const TMethod method, TArgs&&... args)
        : AutoSpCommands(ownerId, useTransaction,
              [self, method, ...bound = std::forward<TArgs>(args)]
              (const uint64_t callbackOwnerId, const bool succeeded, const Core::DbResult& dbResult)
              {
                  std::invoke(method, self, bound..., callbackOwnerId, succeeded, dbResult);
              })
    {
    }

    ~AutoSpCommands();

    AutoSpCommands(const AutoSpCommands&) = delete;
    AutoSpCommands& operator=(const AutoSpCommands&) = delete;

    void Add(Core::DbCommand command);

    [[nodiscard]] bool Empty() const noexcept { return _commands.empty(); }

private:
    // 실제 생성자. **private인 것이 의도다** -- 여기가 열려 있으면 호출부가 다시 람다를
    // 넘기게 되고, 그러면 DB 결과를 받는 코드가 호출부 한가운데에 끼어 읽는 흐름이 끊긴다.
    AutoSpCommands(const uint64_t ownerId, const bool useTransaction, DbCallback callback);

    const uint64_t _ownerId;
    const bool _useTransaction;
    DbCallback _callback;
    std::vector<Core::DbCommand> _commands;
};
