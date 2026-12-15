#include "pch.h"
#include "Processor/DbProcessor.h"
#include "App/WorldPerf.h"

#include "Processor/ProcessorIds.h"
#include "Server/Core/Src/Pipeline/ProducerHolder.h"

namespace
{
    // 일시 오류 뒤 다시 하기 전에 쉬는 시간 = 이 값 x 시도 번호
    constexpr int32_t kRetryBackoffStepMs = 50;
}

DbProcessor::DbProcessor(Core::DbConnectionPool& dbPool, const int32_t maxAttempts)
    : _dbPool(dbPool)
    , _maxAttempts(std::max(maxAttempts, 1))
{
}

void DbProcessor::RegistHandler()
{
    Regist(EWorldMsg::DbExecute, &DbProcessor::OnExecute);
    Regist(EWorldMsg::DbInvoke,  &DbProcessor::OnInvoke);
}

void DbProcessor::Execute(const uint64_t ownerId, std::vector<Core::DbCommand> commands,
                          const bool shouldUseTransaction, Core::DbCallback callback)
{
    if (commands.empty())
    {
        return;
    }

    Core::PushMsg<Core::EProducerType::Db>(
        EWorldMsg::DbExecute, Ids().db, Core::OwnerId{static_cast<int64_t>(ownerId)},
        DbExecuteBody{std::move(commands), shouldUseTransaction, std::move(callback)});
}

void DbProcessor::Post(const uint64_t ownerId, std::function<void()> work)
{
    Core::PushMsg<Core::EProducerType::Db>(
        EWorldMsg::DbInvoke, Ids().db, Core::OwnerId{static_cast<int64_t>(ownerId)},
        DbInvokeBody{std::move(work)});
}

void DbProcessor::OnExecute(const Core::OwnerId& owner, const DbExecuteBody& body)
{
    Core::DbResult resultSets;
    bool isSuccess = true;
    // 꺼져 있으면 시계를 읽지 않는다(꺼짐 = 표시 읽기 + 분기만).
    const bool isTimed = WorldPerf::Instance().IsEnabled();
    const auto startedAt = isTimed ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};

    try
    {
        // 일시 오류는 다시 시도한다: 한 번에 버리면 캐시에는 있는 변경이 DB 에만 없게 된다.
        // 트랜잭션이 통째로 롤백된 뒤 다시 하므로 반쯤 적용된 채 두 번 쓰이지는 않는다.
        for (int32_t attempt = 1;; ++attempt)
        {
            try
            {
                resultSets.clear();
                _dbPool.ForCurrentThread().Execute(body.commands, body.shouldUseTransaction, &resultSets);
                break;
            }
            catch (const Core::DbException& ex)
            {
                if (!ex.IsTransient() || attempt >= _maxAttempts)
                {
                    throw;
                }

                if (ex.IsConnectionLost())
                {
                    _dbPool.ForCurrentThread().Disconnect();
                }
                LOG.Warning(ELogCategory::Db, "DB 일시 오류, 다시 시도한다")
                    .KV("OwnerId", owner.value).KV("SqlState", ex.SqlState()).KV("Attempt", attempt);
                std::this_thread::sleep_for(std::chrono::milliseconds(kRetryBackoffStepMs * attempt));
            }
        }
    }
    // 예외는 전부 실패로 바꾼다: 새면 콜백이 안 불려 로그인처럼 기다리는 쪽이 영영 답을 못 받는다.
    // 실패해도 되돌리지 않고(메모리가 권위) 어긋난 사실만 남기므로 이 로그는 사고 신호라 Error 다.
    catch (const Core::DbException& ex)
    {
        isSuccess = false;
        LOG.Error(ELogCategory::Db, "DB 작업 실패")
            .KV("OwnerId", owner.value)
            .KV("SqlState", ex.SqlState())
            .KV("Message", ex.what());

        // 버리지 않으면 DB 가 살아나도 이 레인은 죽은 핸들을 계속 써서 영영 실패한다.
        if (ex.IsConnectionLost())
        {
            _dbPool.ForCurrentThread().Disconnect();
            LOG.Warning(ELogCategory::Db, "DB 연결이 끊겨 다음 작업에서 다시 연결한다")
                .KV("OwnerId", owner.value).KV("SqlState", ex.SqlState());
        }
    }
    catch (const Core::DbProcedureException& ex)
    {
        // SP 가 스스로 알린 실패라 연결은 멀쩡하다.
        isSuccess = false;
        LOG.Error(ELogCategory::Db, "SP가 오류 코드를 돌려줬다")
            .KV("OwnerId", owner.value)
            .KV("Procedure", ex.Procedure())
            .KV("ReturnValue", ex.ReturnValue());
    }
    catch (const std::exception& ex)
    {
        isSuccess = false;
        LOG.Error(ELogCategory::Db, "DB 작업 중 예외")
            .KV("OwnerId", owner.value)
            .KV("Message", ex.what());
    }

    if (isTimed)
    {
        WorldPerf::Instance().AddDbExecute(std::chrono::steady_clock::now() - startedAt, body.commands.size(),
                                           body.shouldUseTransaction, isSuccess);
    }

    if (body.callback)
    {
        body.callback(static_cast<uint64_t>(owner.value), isSuccess, resultSets);
    }
}

void DbProcessor::OnInvoke(const Core::OwnerId& /*owner*/, const DbInvokeBody& body)
{
    if (body.work)
    {
        body.work();
    }
}
