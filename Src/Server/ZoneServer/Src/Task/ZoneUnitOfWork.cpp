#include "pch.h"
#include "Task/ZoneUnitOfWork.h"

#include "Server/Core/Src/Base/RUID.h"
#include "Server/Core/Src/Network/Session.h"
#include "Server/Core/Src/Network/SessionHolder.h"
#include "Server/Core/Src/Packet/PacketFramer.h"
#include "Server/Common/Src/TaskKind.h"
#include "Server/Common/Src/ErrorCode.h"
#include "Server/Common/Src/Packet/RelayEnvelope.h"
#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Common/Src/Packet/ZonePackets.h"

namespace
{
    // 로그 줄을 만드는 예외(할당 실패 등)를 삼킨다: 로그가 롤백을 건너뛰게 하거나 소멸자의 noexcept 를 깨지 않게.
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
    // 바깥 catch 로그의 단계. 판정 전 = 아무것도 안 했다, 롤백 중 = 되돌리기는 끝났고 클라이언트가 오류 결과를 못 받았을 수 있다,
    // 판정 뒤 = 존 메모리만 반영되고 World·클라이언트에 못 갔을 수 있다.
    std::string_view stage = "판정 전";
    // 소멸자의 어느 return·catch 로 끝나도 마지막에 부른다.
    struct FinishGuard
    {
        ZoneUnitOfWork& self;
        ~FinishGuard() { self.RunOnFinished(); }
    };
    const FinishGuard finishGuard{*this};
    try
    {
        if (std::uncaught_exceptions() > _uncaughtAtStart)
        {
            SetError(EErrorCode::RequestAborted);
        }

        // 프레임까지 전부 판정 앞에서 만든다: 못 만들거나 상한을 넘으면 아직 아무것도 안 보냈으니 롤백으로 셋이 함께 "없던 일"이 된다.
        // 판정 뒤에 한쪽만 빠지면 다시 로그인할 때까지 존·클라이언트와 World 가 갈린다.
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
            // 상태부터 바꾸고 로그는 뒤에 삼키며 쓴다: 로그 할당이 던지면 롤백을 건너뛴다.
            // 재현: ZoneFlowTest.TaskWriteExceptionRollsBackEvenWhenTheLogLineAlsoFailsToAllocate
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
            stage = "롤백 중";

            _ownerUnit->RollbackUoW(*this);
            const auto rolledBack = Tasks().size();
            ClearTasks();
            RunOnRolledBack();

            // 요청 번호 0(우편 만료·처치 즉시 지급)은 알리지 않는다: 짝지을 요청도 바뀐 것도 없다. 클라이언트·봇도 그 오류는 버린다.
            if (_requestPacketId != 0)
            {
                HitFaultPointForTest(EFaultPointForTest::BeforeErrorResult);
                SendTaskError(GetError());
                // 요청 실패(골드 부족 등)는 흔해 Debug 로만.
                LogNoThrow([&] {
                    LOG.Debug(ELogCategory::Zone, "ZoneUnitOfWork 실패로 롤백")
                        .KV("UnitId", _ownerUnit->GetUnitId()).KV("RequestPacketId", _requestPacketId)
                        .KV("ErrorCode", GetError());
                });
                return;
            }

            // 서버가 연 작업의 실패는 여기가 유일한 흔적이라 Warning. 우편 만료는 다시 시도를 미뤄 이 로그도 그 간격으로만 남는다.
            LogNoThrow([&] {
                LOG.Warning(ELogCategory::Zone, "서버가 연 작업 실패로 롤백")
                    .KV("UnitId", _ownerUnit->GetUnitId()).KV("ErrorCode", GetError()).KV("RolledBackTasks", rolledBack);
            });
            return;
        }

        stage = "판정 뒤";

        // 보내기 전에 부른다: 보내기가 던져도 성공에 묶인 정리가 빠지지 않는다.
        RunOnCommitted();

        if (IsEmpty() || !bytes.session)
        {
            return;
        }

        // 이 뒤의 예외(적재 할당)는 되돌리지 않는다: 성공으로 정한 뒤라 되돌리면 판정과 메모리가 거꾸로 갈린다(바깥 catch 가 Error 로).
        HitFaultPointForTest(EFaultPointForTest::BeforeSendFrames);
        bytes.session->SendFrames(bytes.frames);
    }
    catch (const std::exception& ex)
    {
        _sendFailed = stage == "판정 뒤";
        LogNoThrow([&] {
            LOG.Error(ELogCategory::Zone, "ZoneUnitOfWork 결말 중 예외 -- 판정 뒤면 존 메모리만 반영되고 World·클라이언트에 못 갔을 수 있고, 롤백 중이면 클라이언트가 오류 결과를 못 받았을 수 있다")
                .KV("UnitId", _ownerUnit->GetUnitId()).KV("RequestId", GetRequestId()).KV("Stage", stage).KV("What", ex.what());
        });
    }
    catch (...)
    {
        _sendFailed = stage == "판정 뒤";
        LogNoThrow([&] {
            LOG.Error(ELogCategory::Zone, "ZoneUnitOfWork 결말 중 알 수 없는 예외 -- 판정 뒤면 존 메모리만 반영되고 World·클라이언트에 못 갔을 수 있고, 롤백 중이면 클라이언트가 오류 결과를 못 받았을 수 있다")
                .KV("UnitId", _ownerUnit->GetUnitId()).KV("RequestId", GetRequestId()).KV("Stage", stage);
        });
    }
}

std::expected<std::vector<Common::TaskRecord>, EErrorCode> ZoneUnitOfWork::MakeTaskRecords() const
{
    HitFaultPointForTest(EFaultPointForTest::BeforeMakeTaskRecords);

    std::vector<Common::TaskRecord> records;
    records.reserve(Tasks().size());

    for (const auto& task : Tasks())
    {
        auto record = Common::MakeTaskRecord(*task);
        if (!record)
        {
            // 콘텐츠 길이 제한이 먼저 막아야 하는 값이라 여기 닿았다면 검사가 빠진 것이다.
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
        return bytes;
    }

    // SendFrames 가 같은 상한으로 다시 보므로 넘는 것은 여기서 던져 판정 앞 롤백이 되게 한다. 두 본문 크기가 달라 한쪽만 넘을 수 있어 둘 다 본다.
    const auto maxSendBody = bytes.session->Limits().maxSendBody;

    HitFaultPointForTest(EFaultPointForTest::BeforeWorldStreamBytes);

    // 플레이어의 unitId 가 곧 playerId 다.
    const auto clientSessionId = _ownerUnit->GetClientSessionId();
    Common::Z2WUnitOfWorkStream stream{
        .requestId = GetRequestId(),
        .tasks = std::move(records),
    };
    const auto worldPayload = Common::WrapPlayerStream(_ownerUnit->GetUnitId().Value(), clientSessionId,
                                                       static_cast<uint16_t>(Common::Z2WUnitOfWorkStream::kPacketId), Common::ToBytes(stream));

    HitFaultPointForTest(EFaultPointForTest::BeforeTaskResultBytes);

    const auto resultPayload = Common::WrapRelay(clientSessionId, static_cast<uint16_t>(Common::Z2CTaskResult::kPacketId),
                                                 Common::ToBytes(Common::Z2CTaskResult{
                                                     .errorCode = static_cast<int32_t>(EErrorCode::Success),
                                                     .requestPacketId = _requestPacketId,
                                                     .requestId = GetRequestId(),
                                                     .tasks = std::move(stream.tasks),
                                                 }));

    // 한계: 본문은 여전히 세 번 복사된다(ToBytes → Wrap* → AppendFrame). 본문이 1MB 에 가까우면 잠깐 본문의 약 4배를 잡는다.
    bytes.frames.reserve(Core::PacketHeader::HeaderSize() * 2 + worldPayload.size() + resultPayload.size());
    Core::AppendFrame(bytes.frames, PacketId::Z2WPlayerStream, worldPayload, maxSendBody);
    Core::AppendFrame(bytes.frames, PacketId::Z2WRelay, resultPayload, maxSendBody);
    return bytes;
}

void ZoneUnitOfWork::RunOnCommitted() noexcept
{
    // 지역으로 옮겨(이동이라 예외 없음) 돈다: 멤버를 직접 돌면 콜백이 다시 건 push_back 이 반복자를 무효화한다. 다시 건 것은 다음 바퀴에.
    // 콜백이 매번 자기를 다시 걸면 끝나지 않는다 -- 그런 콜백은 두지 않는다.
    // 재현: ZoneFlowTest.OnCommittedRegisteredInsideACallbackRunsAfterTheCurrentOnes
    while (!_onCommitted.empty())
    {
        auto callbacks = std::exchange(_onCommitted, {});
        for (auto& onCommitted : callbacks)
        {
            try
            {
                onCommitted();
            }
            catch (const std::exception& ex)
            {
                LogNoThrow([&] {
                    LOG.Error(ELogCategory::Zone, "OnCommitted 콜백 예외 -- 그 정리만 빠지고 커밋 보내기와 다음 콜백은 그대로 한다")
                        .KV("UnitId", _ownerUnit->GetUnitId()).KV("RequestId", GetRequestId()).KV("What", ex.what());
                });
            }
            catch (...)
            {
                LogNoThrow([&] {
                    LOG.Error(ELogCategory::Zone, "OnCommitted 콜백 알 수 없는 예외 -- 그 정리만 빠지고 커밋 보내기와 다음 콜백은 그대로 한다")
                        .KV("UnitId", _ownerUnit->GetUnitId()).KV("RequestId", GetRequestId());
                });
            }
        }
    }
}

void ZoneUnitOfWork::RunOnRolledBack() noexcept
{
    for (auto& onRolledBack : std::exchange(_onRolledBack, {}))
    {
        try
        {
            onRolledBack();
        }
        catch (const std::exception& ex)
        {
            LogNoThrow([&] {
                LOG.Error(ELogCategory::Zone, "OnRolledBack 콜백 예외 -- 그 되돌리기만 빠지고 다음 콜백과 오류 결과는 그대로 한다")
                    .KV("UnitId", _ownerUnit->GetUnitId()).KV("RequestId", GetRequestId()).KV("What", ex.what());
            });
        }
        catch (...)
        {
            LogNoThrow([&] {
                LOG.Error(ELogCategory::Zone, "OnRolledBack 콜백 알 수 없는 예외 -- 그 되돌리기만 빠지고 다음 콜백과 오류 결과는 그대로 한다")
                    .KV("UnitId", _ownerUnit->GetUnitId()).KV("RequestId", GetRequestId());
            });
        }
    }
}

void ZoneUnitOfWork::RunOnFinished() noexcept
{
    if (!_onFinished)
    {
        return;
    }
    try
    {
        // 판정 뒤 보내기 실패면 태스크 결과가 안 갔다: 성공이라 하면 결과를 받은 클라이언트의 가방·골드가 실제와 다르다.
        // 재현: ZoneFlowShopTest.ExceptionAfterTheCommitDecisionDoesNotReportSuccess
        const auto errorCode = _sendFailed ? static_cast<int32_t>(EErrorCode::TaskSendFailed)
            : HasError()                   ? GetError()
                                           : static_cast<int32_t>(EErrorCode::Success);
        _onFinished(errorCode);
    }
    catch (const std::exception& ex)
    {
        LogNoThrow([&] {
            LOG.Error(ELogCategory::Zone, "OnFinished 콜백 예외 -- 요청 결과 패킷이 안 갔을 수 있다")
                .KV("UnitId", _ownerUnit->GetUnitId()).KV("RequestId", GetRequestId()).KV("What", ex.what());
        });
    }
    catch (...)
    {
        LogNoThrow([&] {
            LOG.Error(ELogCategory::Zone, "OnFinished 콜백 알 수 없는 예외 -- 요청 결과 패킷이 안 갔을 수 있다")
                .KV("UnitId", _ownerUnit->GetUnitId()).KV("RequestId", GetRequestId());
        });
    }
}

void ZoneUnitOfWork::HitFaultPointForTest(const EFaultPointForTest point)
{
    if (const auto hook = s_faultHookForTest.load(std::memory_order_relaxed); hook != nullptr)
    {
        hook(point);
    }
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
        return;
    }

    Common::SendRelay(worldSession, PacketId::Z2WRelay, _ownerUnit->GetClientSessionId(), Common::Z2CTaskResult{
        .errorCode = errorCode,
        .requestPacketId = _requestPacketId,
        .requestId = GetRequestId(),
    });
}
