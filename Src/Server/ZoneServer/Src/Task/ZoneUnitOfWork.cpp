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

namespace
{
    // 로그 한 줄을 쓰되 그 안의 예외(줄을 만드는 할당 실패 등)는 삼킨다 -- 로그가 결말(롤백)을 건너뛰게 하거나 소멸자의 noexcept 를
    // 깨지 않게 한다(리뷰 C1-01, 2026-12-07). 쓰기 단계의 예외는 LogEntry 소멸자가 이미 삼킨다.
    template <typename TWrite>
    void LogNoThrow(TWrite&& write) noexcept
    {
        try
        {
            write();
        }
        catch (...)
        {
        }
    }
}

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

        // **보낼 바이트는 전부 성공 판정 앞에서 만든다**(3차 리뷰 C1-01, 리뷰 C1-03 2026-12-07). 태스크 기록 하나라도 못 만들거나,
        // 만드는 중 예외(bad_alloc 등)가 나면 실패로 바꿔 아래 롤백 경로를 그대로 탄다 -- 아직 아무것도 보내지 않았으므로 존 메모리·
        // 클라이언트·World 가 함께 "없던 일"이 된다. 성공으로 커밋한 뒤 일부만 빠뜨리면 World 가 스트림 전체를 버려 다시 로그인할 때까지
        // 존과 World 가 갈린다. World 봉투·클라이언트 결과 바이트도 여기서 만들어, 판정 뒤에는 세션에 넘기기만 한다.
        CommitBytes bytes;
        if (!HasError() && !IsEmpty())
        {
            try
            {
                if (auto made = MakeTaskRecords())
                {
                    bytes = MakeCommitBytes(std::move(*made));
                }
                else
                {
                    SetError(made.error());
                }
            }
            // **상태부터 바꾸고 로그는 그 뒤, 삼키면서 쓴다**(리뷰 C1-01, 2026-12-07). 메모리가 정말 모자라면 로그 줄을 만드는 할당도
            // 던지는데, 로그가 앞이면 그 예외가 바깥 catch 로 빠져 롤백을 건너뛴다(ZoneFlowTest ...LogLineAlsoFailsToAllocate).
            catch (const std::exception& ex)
            {
                SetError(EErrorCode::TaskWriteFailed);
                LogNoThrow([&] {
                    LOG.Error(ELogCategory::Zone, "보낼 바이트 만드는 중 예외 -- 작업 단위를 롤백한다")
                        .KV("UnitId", _ownerUnit->GetUnitId()).KV("RequestId", GetRequestId()).KV("What", ex.what());
                });
            }
            catch (...)
            {
                SetError(EErrorCode::TaskWriteFailed);
                LogNoThrow([&] {
                    LOG.Error(ELogCategory::Zone, "보낼 바이트 만드는 중 알 수 없는 예외 -- 작업 단위를 롤백한다")
                        .KV("UnitId", _ownerUnit->GetUnitId()).KV("RequestId", GetRequestId());
                });
            }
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
                SendTaskError(GetError());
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

        if (IsEmpty() || !bytes.session)
        {
            // 상태를 하나도 바꾸지 않은 요청(조회만, 또는 이번 틱에 만료된 우편이 없음) --
            // 보낼 것이 없다. 에러가 아니므로 클라이언트에도 알릴 것이 없다.
            // World 링크가 없거나 끊긴 유닛(몬스터 등)도 돌려줄 곳이 없다.
            return;
        }

        // 여기부터는 만든 바이트를 넘기기만 한다: World 에 먼저, 같은 태스크 목록의 결과를 클라이언트에.
        // 이 뒤의 예외(세션 안 프레임 할당·큐 넣기)는 이미 일부를 보냈을 수 있어 되돌리지 않는다 -- 되돌리면 World 가 받은 스트림과
        // 존 메모리가 거꾸로 갈린다(리뷰 C1-03 남은 부분, code-review 2026-12-07 "나중"). 바깥 catch 가 Error 로 남긴다.
        bytes.session->SendPacket(PacketId::Z2WPlayerStream, bytes.worldStream);
        bytes.session->SendPacket(PacketId::Z2WRelay, bytes.taskResult);
    }
    catch (const std::exception& ex)
    {
        LogNoThrow([&] {
            LOG.Error(ELogCategory::Zone, "ZoneUnitOfWork 커밋 중 예외 -- 성공 판정 뒤라면 존 메모리만 반영되고 World·클라이언트에 못 갔을 수 있다")
                .KV("UnitId", _ownerUnit->GetUnitId()).KV("What", ex.what());
        });
    }
    catch (...)
    {
        LogNoThrow([&] {
            LOG.Error(ELogCategory::Zone, "ZoneUnitOfWork 커밋 중 알 수 없는 예외 -- 성공 판정 뒤라면 존 메모리만 반영되고 World·클라이언트에 못 갔을 수 있다")
                .KV("UnitId", _ownerUnit->GetUnitId());
        });
    }
}

std::expected<std::vector<Common::TaskRecord>, EErrorCode> ZoneUnitOfWork::MakeTaskRecords() const
{
    if (const auto hook = s_faultHookForTest.load(std::memory_order_relaxed); hook != nullptr)
    {
        hook(EFaultPointForTest::BeforeMakeTaskRecords);
    }

    std::vector<Common::TaskRecord> records;
    records.reserve(Tasks().size());

    for (const auto& task : Tasks())
    {
        // 본문 모양은 모든 태스크가 같다(Core::PairedTask: 값 구조체 New + Prev). 종류마다 분기할 것이 없다.
        auto record = Common::MakeTaskRecord(*task);
        if (!record)
        {
            // 문자열·목록이 uint16 상한을 넘었다. 콘텐츠 길이 제한이 먼저 막아야 하는 값이라 여기 닿았다면 검사가 빠진 것이다.
            LOG.Error(ELogCategory::Zone, "태스크 본문 직렬화 실패(길이·개수 상한 초과) -- 작업 단위를 롤백한다")
                .KV("UnitId", _ownerUnit->GetUnitId()).KV("RequestId", GetRequestId()).KV("TaskKind", task->Kind());
            return std::unexpected(record.error());
        }
        records.push_back(std::move(*record));
    }

    return records;
}

ZoneUnitOfWork::CommitBytes ZoneUnitOfWork::MakeCommitBytes(std::vector<Common::TaskRecord>&& records) const
{
    CommitBytes bytes;
    bytes.session = WorldSession();
    if (!bytes.session)
    {
        // 주인이 없는 유닛(몬스터)이거나 링크가 끊겼다 -- 돌려줄 곳이 없어 만들 것도 없다.
        return bytes;
    }

    if (const auto hook = s_faultHookForTest.load(std::memory_order_relaxed); hook != nullptr)
    {
        hook(EFaultPointForTest::BeforeWorldStreamBytes);
    }

    // World 로 가는 변경 스트림. 주인(playerId)과 접속은 봉투에 싣는다. 플레이어의 unitId 가 곧 playerId 다.
    const auto clientSessionId = _ownerUnit->GetClientSessionId();
    Common::Z2WUnitOfWorkStream stream{
        .requestId = GetRequestId(),
        .tasks = std::move(records),
    };
    bytes.worldStream = Common::WrapPlayerStream(_ownerUnit->GetUnitId().Value(), clientSessionId,
                                                 static_cast<uint16_t>(Common::Z2WUnitOfWorkStream::kPacketId), Common::ToBytes(stream));

    // 같은 태스크 목록을 클라이언트 결과로(Zone 은 클라이언트와 직접 연결되지 않아 World 를 거치는 봉투에 담는다).
    bytes.taskResult = Common::WrapRelay(clientSessionId, static_cast<uint16_t>(Common::Z2CTaskResult::kPacketId),
                                         Common::ToBytes(Common::Z2CTaskResult{
                                             .errorCode = static_cast<int32_t>(EErrorCode::Success),
                                             .requestPacketId = _requestPacketId,
                                             .requestId = GetRequestId(),
                                             .tasks = std::move(stream.tasks),
                                         }));
    return bytes;
}

Core::Session::SPtr ZoneUnitOfWork::WorldSession() const
{
    auto* const worldLink = _ownerUnit->GetWorldLink();
    return worldLink != nullptr ? worldLink->Get() : nullptr;
}

void ZoneUnitOfWork::SendTaskError(const int32_t errorCode) const
{
    const auto worldSession = WorldSession();
    if (!worldSession)
    {
        // 주인이 없는 유닛(몬스터)의 변경은 돌려줄 클라이언트가 없다.
        return;
    }

    // Zone은 클라이언트와 직접 연결되지 않으므로 World를 거치는 봉투에 담아 보낸다. 되돌렸으므로 태스크는 없다.
    Common::SendRelay(worldSession, PacketId::Z2WRelay, _ownerUnit->GetClientSessionId(), Common::Z2CTaskResult{
        .errorCode = errorCode,
        .requestPacketId = _requestPacketId,
        .requestId = GetRequestId(),
    });
}
