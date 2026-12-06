#include "pch.h"
#include "Task/ZoneUnitOfWork.h"

#include "Player/PlayerTask.h"

#include "Server/Core/Src/Base/RUID.h"
#include "Server/Core/Src/Network/Session.h"
#include "Server/Core/Src/Network/SessionHolder.h"
#include "Server/Core/Src/Packet/ByteWriter.h"
#include "Server/Common/Src/ErrorCode.h"
#include "Server/Common/Src/Packet/RelayEnvelope.h"
#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Common/Src/Packet/ZonePackets.h"
#include "Server/Common/Src/TaskKind.h"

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
        Core::ByteWriter writer;

        // **여기가 태스크의 뜻을 아는 유일한 자리다.** 태스크는 값만 들고 있고, 어떤 값을
        // 어떤 순서로 쓰는지는 이 분기가 정한다. 새 태스크를 추가하면 case를 하나 더 쓴다.
        switch (static_cast<Common::ETaskType>(task->Kind()))
        {
        case Common::ETaskType::MailAdd:
            // 추가는 New(들어온 우편)를 내보낸다.
            // 추가/삭제가 같은 포맷(원본 전체)이다 -- 삭제에 지워진 내용이 통째로 있어야 롤백과 클라이언트 적용이 된다.
            writer << static_cast<const AddMailTask&>(*task).Info().New();
            break;

        case Common::ETaskType::MailDel:
            // 삭제는 Prev(지워진 우편)를 내보낸다 -- 받는 쪽이 어느 우편이 사라졌는지
            // 알아야 하고, 클라이언트는 그 mailId를 자기 목록에서 지운다.
            writer << static_cast<const RemoveMailTask&>(*task).Info().Prev();
            break;

        case Common::ETaskType::CurrencyUpdate:
            {
                const auto& currencyTask = static_cast<const CurrencyTask&>(*task);
                writer << currencyTask.Type() << currencyTask.Value().New() << currencyTask.Value().Prev();
            }
            break;

        case Common::ETaskType::ItemAdd:
            // 새 묶음 전체(itemId·종류·개수). 받는 쪽은 그대로 가방에 넣는다.
            writer << static_cast<const AddItemTask&>(*task).Info().New();
            break;

        case Common::ETaskType::ItemCount:
            {
                // itemId, 종류, 새 개수, 이전 개수. World 는 이전 개수로 캐시와 맞는지 보고, 클라이언트는 새 개수로 덮는다.
                const auto& countTask = static_cast<const ItemCountTask&>(*task);
                writer << countTask.ItemId() << countTask.ItemType() << countTask.Count().New() << countTask.Count().Prev();
            }
            break;

        case Common::ETaskType::LevelUpdate:
            {
                // 새 LevelInfo(레벨 1 + 경험치 4) + 이전 LevelInfo = 10바이트. World 는 이전 값으로 캐시와 맞는지 보고, 클라이언트는 새 값으로 덮는다.
                const auto& levelTask = static_cast<const LevelTask&>(*task);
                writer << levelTask.Info().New() << levelTask.Info().Prev();
            }
            break;

        case Common::ETaskType::None:
        default:
            LOG.Error(ELogCategory::Zone, "직렬화할 줄 모르는 태스크 -- 빈 본문으로 나간다")
                .KV("TaskKind", task->Kind());
            break;
        }

        records.push_back(Common::TaskRecord{.kind = task->Kind(), .payload = writer.TakeBuffer()});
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
