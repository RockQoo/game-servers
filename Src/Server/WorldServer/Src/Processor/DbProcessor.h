#pragma once

#include "Server/Core/Src/Db/DbCommand.h"
#include "Server/Core/Src/Db/DbConnectionPool.h"
#include "Processor/WorldMsg.h"

#include "Server/Core/Src/Pipeline/MessageProcessor.h"

// `DbExecute` 메시지의 본문. **SP 목록 하나가 트랜잭션 하나다.**
struct DbExecuteBody final
{
    std::vector<Core::DbCommand> commands;
    bool useTransaction{};
    Core::DbCallback callback;
};

// `DbInvoke` 메시지의 본문. SP가 아닌 일을 블로킹 허용 레인에서 돌릴 때만 쓴다.
struct DbInvokeBody final
{
    std::function<void()> work;
};

// DB 레인에서 도는 프로세서.
//
// **왜 클래스로 있는가**: 커넥션 획득 · 트랜잭션 경계 · 실패 정책 · 결과 통지가 한 벌로
// 묶여 다녀야 하는데, 이게 흩어지면 DB 레인에 일을 던지는 자리마다 try/catch를 다시 쓰게
// 된다. 실제로 쿠폰 청크 경로가 그 상태였다.
//
// 아래 static 함수는 **어느 레인에서나** 부를 수 있고(PushMsg가 전역이라 객체가 필요 없다),
// 넘긴 일은 전부 ownerId가 배정한 DB 스레드에서 돈다.
class DbProcessor final : public Core::MessageProcessor
{
public:
    // maxAttempts: 일시 오류일 때 한 트랜잭션을 몇 번까지 해 볼지(처음 포함, world.cfg db.max_attempts).
    DbProcessor(Core::DbConnectionPool& dbPool, const int32_t maxAttempts);

    [[nodiscard]] std::string_view Name() const override { return "Db"; }
    void RegistHandler() override;

    // SP 목록을 DB 레인에서 실행한다. **여기가 DB 실패 정책이 있는 유일한 자리다.**
    //
    // ownerId는 **플레이어 단위(playerId)**로 잡는 것이 원칙이다 -- 세션이 아니라 그
    // 플레이어에 묶이는 일이라, 재접속으로 세션이 바뀌어도 한 사람의 쓰기가 도착 순서대로
    // 직렬화된다.
    static void Execute(const uint64_t ownerId, std::vector<Core::DbCommand> commands,
                        const bool useTransaction, Core::DbCallback callback);

    // SP가 아닌 일을 DB 레인에서 돌린다. **Execute가 주는 실패 정책이 붙지 않으므로**,
    // SP를 실행할 것이면 반드시 Execute를 쓴다. 블로킹이 허용되는 레인이라는 점만 빌리는
    // 용도다.
    static void Post(const uint64_t ownerId, std::function<void()> work);

private:
    void OnExecute(const Core::OwnerId& owner, const DbExecuteBody& body);
    void OnInvoke(const Core::OwnerId& owner, const DbInvokeBody& body);

    Core::DbConnectionPool& _dbPool;
    const int32_t _maxAttempts;
};
