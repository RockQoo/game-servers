#pragma once

#include "Server/Core/Src/Db/DbCommand.h"
#include "Server/Core/Src/Db/DbConnectionPool.h"
#include "Processor/WorldMsg.h"

#include "Server/Core/Src/Pipeline/MessageProcessor.h"

// SP 목록 하나가 트랜잭션 하나다.
struct DbExecuteBody final
{
    std::vector<Core::DbCommand> commands;
    bool shouldUseTransaction{};
    Core::DbCallback callback;
};

struct DbInvokeBody final
{
    std::function<void()> work;
};

// 커넥션·트랜잭션 경계·실패 정책·결과 통지를 한 곳에 묶는다: 흩어지면 DB 일을 던지는 자리마다 try/catch 를 다시 쓴다.
// static 함수는 어느 레인에서나 부를 수 있고, 일은 ownerId 가 배정한 DB 스레드에서 돈다.
class DbProcessor final : public Core::MessageProcessorBase
{
public:
    // maxAttempts: 일시 오류일 때 처음 포함 시도 횟수.
    DbProcessor(Core::DbConnectionPool& dbPool, const int32_t maxAttempts);

    [[nodiscard]] std::string_view Name() const override { return "Db"; }
    void RegistHandler() override;

    // DB 실패 정책은 여기에만 있다. ownerId 는 playerId 가 원칙이다: 재접속으로 세션이 바뀌어도 한 사람의 쓰기가 순서대로 간다.
    static void Execute(const uint64_t ownerId, std::vector<Core::DbCommand> commands,
                        const bool shouldUseTransaction, Core::DbCallback callback);

    // 블로킹 허용 레인만 빌린다: 실패 정책이 붙지 않으므로 SP 는 반드시 Execute 로.
    static void Post(const uint64_t ownerId, std::function<void()> work);

private:
    void OnExecute(const Core::OwnerId& owner, const DbExecuteBody& body);
    void OnInvoke(const Core::OwnerId& owner, const DbInvokeBody& body);

    Core::DbConnectionPool& _dbPool;
    const int32_t _maxAttempts;
};
