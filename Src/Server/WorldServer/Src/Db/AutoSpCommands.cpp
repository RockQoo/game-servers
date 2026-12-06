#include "pch.h"

#include "Db/AutoSpCommands.h"

AutoSpCommands::AutoSpCommands(const uint64_t ownerId, const bool useTransaction)
    : AutoSpCommands(ownerId, useTransaction, DbCallback{})
{
}

AutoSpCommands::AutoSpCommands(const uint64_t ownerId,
                               const bool useTransaction, DbCallback callback)
    : _ownerId(ownerId)
    , _useTransaction(useTransaction)
    , _callback(std::move(callback))
{
}

void AutoSpCommands::Add(Core::DbCommand command)
{
    _commands.push_back(std::move(command));
}

AutoSpCommands::~AutoSpCommands()
{
    // 소멸자에서 던지지 않는 것이 이 클래스의 계약이다 -- 예외가 스택 되감기 중에 나가면
    // std::terminate로 프로세스가 죽는다. 여기서는 넘기기만 하고, 실행과 실패 처리는
    // DbProcessor가 DB 레인에서 한다.
    DbProcessor::Execute(_ownerId, std::move(_commands), _useTransaction, std::move(_callback));
}
