#include "pch.h"
#include "Processor/DbProcessor.h"
#include "App/WorldPerf.h"

#include "Processor/ProcessorIds.h"
#include "Server/Core/Src/Pipeline/ProducerHolder.h"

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
                          const bool useTransaction, Core::DbCallback callback)
{
    if (commands.empty())
    {
        return;
    }

    Core::PushMsg<Core::EProducerType::Db>(
        EWorldMsg::DbExecute, Ids().db, Core::OwnerId{static_cast<int64_t>(ownerId)},
        DbExecuteBody{std::move(commands), useTransaction, std::move(callback)});
}

void DbProcessor::Post(const uint64_t ownerId, std::function<void()> work)
{
    Core::PushMsg<Core::EProducerType::Db>(
        EWorldMsg::DbInvoke, Ids().db, Core::OwnerId{static_cast<int64_t>(ownerId)},
        DbInvokeBody{std::move(work)});
}

void DbProcessor::OnExecute(const Core::OwnerId& owner, const DbExecuteBody& body)
{
    Core::DbResult dbResult;
    bool succeeded = true;
    // 부하 지표: 꺼져 있으면 시계를 읽지 않는다(12-07 4차 리뷰 C1-07 -- '꺼짐 = 표시 읽기 + 분기'를 지키게). 표시는 기동 때 한 번 정해진다.
    const bool timed = WorldPerf::Instance().IsEnabled();
    const auto startedAt = timed ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};

    try
    {
        // 커넥션은 **DB 레인 스레드마다 하나씩**(Core::DbConnectionPool)이라 여기에 락이 없다.
        //
        // **일시 오류는 몇 번 다시 시도한다**(처음 포함 _maxAttempts 번, world.cfg db.max_attempts). 연결 끊김(08xxx), 교착 희생(40001), 타임아웃(HYT00)은
        // 다시 하면 될 수 있는데, 한 번에 버리면 메모리(캐시)에는 있는 변경이 DB 에만 없게 된다.
        // 트랜잭션 하나가 통째로 롤백된 뒤 다시 하므로 반쯤 적용된 채 두 번 쓰이지는 않는다.
        for (int32_t attempt = 1;; ++attempt)
        {
            try
            {
                dbResult.clear();
                _dbPool.ForCurrentThread().Execute(body.commands, body.useTransaction, &dbResult);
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
                std::this_thread::sleep_for(std::chrono::milliseconds(50 * attempt));
            }
        }
    }
    // **예외는 전부 여기서 실패로 바꾼다.** 새어 나가면 콜백이 불리지 않아 로그인처럼 결과를
    // 기다리는 쪽이 영영 답을 못 받는다. 다시 시도해도 실패하면 되돌리지 않는다. 메모리를
    // 권위로 보고, 어긋난 사실만 남겨 운영이 대응한다 -- 그래서 이 로그가 찍힌다는 것 자체가
    // 사고 신호이고, Debug가 아니라 Error 레벨이어야 한다.
    catch (const Core::DbException& ex)
    {
        succeeded = false;
        LOG.Error(ELogCategory::Db, "DB 작업 실패")
            .KV("OwnerId", owner.value)
            .KV("SqlState", ex.SqlState())
            .KV("Message", ex.what());

        // SQLSTATE 08xxx 는 연결 자체가 죽었다는 뜻이다. 핸들을 버려 두지 않으면 이 레인은
        // DB 가 살아나도 죽은 핸들을 계속 써서 영영 실패한다 -- 다음 작업이 새로 연결하게 한다.
        if (ex.IsConnectionLost())
        {
            _dbPool.ForCurrentThread().Disconnect();
            LOG.Warning(ELogCategory::Db, "DB 연결이 끊겨 다음 작업에서 다시 연결한다")
                .KV("OwnerId", owner.value).KV("SqlState", ex.SqlState());
        }
    }
    catch (const Core::DbProcedureException& ex)
    {
        // SP 가 스스로 알린 실패(업무 거절, CATCH 가 잡은 오류). 연결은 멀쩡하다.
        succeeded = false;
        LOG.Error(ELogCategory::Db, "SP가 오류 코드를 돌려줬다")
            .KV("OwnerId", owner.value)
            .KV("Procedure", ex.Procedure())
            .KV("ReturnValue", ex.ReturnValue());
    }
    catch (const std::exception& ex)
    {
        succeeded = false;
        LOG.Error(ELogCategory::Db, "DB 작업 중 예외")
            .KV("OwnerId", owner.value)
            .KV("Message", ex.what());
    }

    // 부하 지표(켰을 때만): 다시 시도까지 포함한 실행 시간(콜백은 빼고).
    if (timed)
    {
        WorldPerf::Instance().AddDbExecute(std::chrono::steady_clock::now() - startedAt, body.commands.size(), body.useTransaction, succeeded);
    }

    if (body.callback)
    {
        body.callback(static_cast<uint64_t>(owner.value), succeeded, dbResult);
    }
}

void DbProcessor::OnInvoke(const Core::OwnerId& /*owner*/, const DbInvokeBody& body)
{
    if (body.work)
    {
        body.work();
    }
}
