#include "pch.h"
#include "Task/ZoneUnitOfWork.h"

#include "Server/Core/Src/Base/RUID.h"
#include "Server/Core/Src/Network/Session.h"
#include "Server/Core/Src/Network/SessionHolder.h"
#include "Server/Common/Src/TaskKind.h"
#include "Server/Common/Src/ErrorCode.h"
#include "Server/Common/Src/Packet/RelayEnvelope.h"
#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Common/Src/Packet/ZonePackets.h"

ZoneUnitOfWork::ZoneUnitOfWork(Unit* const ownerUnit)
    : Core::UnitOfWork(static_cast<uint64_t>(ownerUnit->GetUnitId().Value()), Core::Ruid::Create())
    , _requestPacketId(0)
    , _ownerUnit(ownerUnit)
    , _contentLock(ownerUnit->LockContentShared())
    , _frozen(ownerUnit->IsCrossingZone())
    , _uncaughtAtStart(std::uncaught_exceptions())
{
}

ZoneUnitOfWork::~ZoneUnitOfWork() noexcept
{
    try
    {
        // **예외로 빠져나가는 중이면 실패다.** 처리가 중간에 끊겼으므로 기록된 변경까지만 되돌린다.
        if (std::uncaught_exceptions() > _uncaughtAtStart)
        {
            SetError(EErrorCode::RequestAborted);
        }

        if (HasError())
        {
            // **되돌리는 방법은 주인만 안다.** 이 클래스는 모델 목록을 들고 있지 않는다.
            _ownerUnit->RollbackUoW(*this);
            const auto rolledBack = Tasks().size();
            ClearTasks();

            // 되돌렸으므로 클라이언트가 적용할 태스크는 없다 -- 에러 코드만 알려준다.
            // 서버가 스스로 연 작업(요청 번호 0: 우편 만료·처치 즉시 지급)은 알리지 않는다 -- 클라이언트는 요청한 적이 없어 짝지을 것이 없고
            // 바뀐 것도 없다(되돌렸다). 클라이언트·봇도 요청 번호 0 의 오류는 버린다(2차 리뷰 C1-02).
            if (_requestPacketId != 0)
            {
                // 요청 실패(골드 부족 등)는 흔한 일이라 Debug 로만 남긴다.
                SendTaskResult(GetError(), {});
                LOG.Debug(ELogCategory::Zone, "ZoneUnitOfWork 실패로 롤백")
                    .KV("UnitId", _ownerUnit->GetUnitId()).KV("RequestPacketId", _requestPacketId)
                    .KV("ErrorCode", GetError());
                return;
            }

            // 서버가 연 작업의 실패는 아무에게도 알리지 않으므로 여기가 유일한 흔적이다 -- Warning 으로 남긴다(3차 리뷰 C1-02).
            // 되풀이되는 작업(우편 만료)은 주인이 다시 시도를 미뤄(MailModel::PostponeAndRemoveExpiredMails) 이 로그도 그 간격으로만 남는다.
            LOG.Warning(ELogCategory::Zone, "서버가 연 작업 실패로 롤백")
                .KV("UnitId", _ownerUnit->GetUnitId()).KV("ErrorCode", GetError()).KV("RolledBackTasks", rolledBack);
            return;
        }

        if (IsEmpty())
        {
            // 상태를 하나도 바꾸지 않은 요청(조회만, 또는 이번 틱에 만료된 우편이 없음) --
            // 보낼 것이 없다. 에러가 아니므로 클라이언트에도 알릴 것이 없다.
            return;
        }

        // 성공 경로에서 딱 한 번만 태스크를 바이트로 만들고, World 에 보낸 뒤 같은 목록을 클라이언트 결과로 넘긴다.
        Common::Z2WUnitOfWorkStream stream{
            .requestId = GetRequestId(),
            .tasks = MakeTaskRecords(),
        };
        SendToWorld(stream);
        SendTaskResult(static_cast<int32_t>(EErrorCode::Success), std::move(stream.tasks));
    }
    catch (const std::exception& ex)
    {
        LOG.Error(ELogCategory::Zone, "ZoneUnitOfWork 커밋 중 예외")
            .KV("UnitId", _ownerUnit->GetUnitId()).KV("What", ex.what());
    }
    catch (...)
    {
        LOG.Error(ELogCategory::Zone, "ZoneUnitOfWork 커밋 중 알 수 없는 예외")
            .KV("UnitId", _ownerUnit->GetUnitId());
    }
}

std::vector<Common::TaskRecord> ZoneUnitOfWork::MakeTaskRecords() const
{
    std::vector<Common::TaskRecord> records;
    records.reserve(Tasks().size());

    for (const auto& task : Tasks())
    {
        // 본문 모양은 모든 태스크가 같다(Core::PairedTask: 값 구조체 New + Prev). 종류마다 분기할 것이 없다.
        records.push_back(Common::MakeTaskRecord(*task));
    }

    return records;
}

void ZoneUnitOfWork::SendToWorld(const Common::Z2WUnitOfWorkStream& stream) const
{
    auto* const worldLink = _ownerUnit->GetWorldLink();
    if (worldLink == nullptr)
    {
        return;
    }

    const auto worldSession = worldLink->Get();
    if (!worldSession)
    {
        return;
    }

    // 주인(playerId)과 접속은 봉투에 싣는다. 플레이어의 unitId 가 곧 playerId 다.
    Common::SendPlayerStream(worldSession, PacketId::Z2WPlayerStream, Common::PlayerId{_ownerUnit->GetUnitId().Value()},
                             _ownerUnit->GetClientSessionId(), stream);
}

void ZoneUnitOfWork::SendTaskResult(const int32_t errorCode, std::vector<Common::TaskRecord>&& tasks) const
{
    const auto clientSessionId = _ownerUnit->GetClientSessionId();
    auto* const worldLink = _ownerUnit->GetWorldLink();
    if (worldLink == nullptr)
    {
        // 주인이 없는 유닛(몬스터)의 변경은 돌려줄 클라이언트가 없다.
        return;
    }

    const auto worldSession = worldLink->Get();
    if (!worldSession)
    {
        return;
    }

    // Zone은 클라이언트와 직접 연결되지 않으므로 World를 거치는 봉투에 담아 보낸다.
    Common::SendRelay(worldSession, PacketId::Z2WRelay, clientSessionId, Common::Z2CTaskResult{
        .errorCode = errorCode,
        .requestPacketId = _requestPacketId,
        .requestId = GetRequestId(),
        .tasks = std::move(tasks),
    });
}
