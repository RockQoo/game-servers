#include "pch.h"
#include "Task/ZoneUnitOfWork.h"

#include "Player/PlayerTask.h"

#include "Server/Core/Src/Base/RUID.h"
#include "Server/Core/Src/Network/Session.h"
#include "Server/Core/Src/Network/SessionHolder.h"
#include "Server/Core/Src/Packet/BinaryWriter.h"
#include "Server/Common/Src/ErrorCode.h"
#include "Server/Common/Src/Packet/RelayEnvelope.h"
#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Common/Src/Packet/ZonePackets.h"
#include "Server/Common/Src/TaskKind.h"

namespace
{
    // 추가/삭제 태스크가 같은 포맷(원본 전체)을 쓴다 -- 삭제 태스크에 지워진 내용이 통째로
    // 들어 있어야 롤백(= 되살리기)과 클라이언트 적용이 가능하기 때문이다.
    void WriteMail(Core::BinaryWriter& binaryWriter, const Common::MailInfo& info)
    {
        binaryWriter.Write(info.mailId);
        binaryWriter.WriteString(info.title);
        binaryWriter.WriteString(info.body);
        binaryWriter.Write(info.sendUt);
        binaryWriter.Write(info.endUt);
    }
}

ZoneUnitOfWork::ZoneUnitOfWork(Unit* const ownerUnit)
    : Core::UnitOfWork(static_cast<uint64_t>(ownerUnit->GetUnitId().Value()), Core::Ruid::Create())
    , _requestPacketId(0)
    , _ownerUnit(ownerUnit)
    , _contentLock(ownerUnit->LockContentShared())
    , _frozen(ownerUnit->IsCrossingZone())
{
}

ZoneUnitOfWork::~ZoneUnitOfWork() noexcept
{
    try
    {
        if (HasError())
        {
            // **되돌리는 방법은 주인만 안다.** 이 클래스는 모델 목록을 들고 있지 않는다.
            _ownerUnit->RollbackUoW(*this);
            ClearTasks();

            // 되돌렸으므로 클라이언트가 적용할 태스크는 없다 -- 에러 코드만 알려준다.
            SendTaskResult(GetError(), {});

            LOG.Debug(ELogCategory::Zone, "ZoneUnitOfWork 실패로 롤백")
                .KV("UnitId", _ownerUnit->GetUnitId()).KV("RequestPacketId", _requestPacketId)
                .KV("ErrorCode", GetError());
            return;
        }

        if (IsEmpty())
        {
            // 상태를 하나도 바꾸지 않은 요청(조회만, 또는 이번 틱에 만료된 우편이 없음) --
            // 보낼 것이 없다. 에러가 아니므로 클라이언트에도 알릴 것이 없다.
            return;
        }

        // 성공 경로에서 딱 한 번만 직렬화하고, 그 바이트를 World와 클라이언트가 공유한다.
        const auto stream = Serialize();
        SendToWorld(stream);
        SendTaskResult(static_cast<int32_t>(EErrorCode::Success), stream);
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

std::vector<byte> ZoneUnitOfWork::Serialize() const
{
    Core::BinaryWriter binaryWriter;
    binaryWriter.Write(GetOwnerId());
    binaryWriter.Write(static_cast<uint16_t>(Tasks().size()));

    for (const auto& task : Tasks())
    {
        // 길이 자리를 먼저 잡고 본문을 같은 버퍼에 이어 쓴 뒤 길이를 채운다(WriteAt). 태스크마다
        // 버퍼를 따로 만들어 쓰고 다시 복사하던 것을 없앴다.
        binaryWriter.Write(task->Kind());
        const size_t lengthOffset = binaryWriter.Size();
        binaryWriter.Write(uint32_t{0});
        const size_t payloadBegin = binaryWriter.Size();
        auto& taskBinaryWriter = binaryWriter;

        // **여기가 태스크의 뜻을 아는 유일한 자리다.** 태스크는 값만 들고 있고, 어떤 값을
        // 어떤 순서로 쓰는지는 이 분기가 정한다. 새 태스크를 추가하면 case를 하나 더 쓴다.
        switch (static_cast<Common::ETaskType>(task->Kind()))
        {
        case Common::ETaskType::MailAdd:
            // 추가는 New(들어온 우편)를 내보낸다.
            WriteMail(taskBinaryWriter, static_cast<const AddMailTask&>(*task).Info().New());
            break;

        case Common::ETaskType::MailDel:
            // 삭제는 Prev(지워진 우편)를 내보낸다 -- 받는 쪽이 어느 우편이 사라졌는지
            // 알아야 하고, 클라이언트는 그 mailId를 자기 목록에서 지운다.
            WriteMail(taskBinaryWriter, static_cast<const RemoveMailTask&>(*task).Info().Prev());
            break;

        case Common::ETaskType::CurrencyUpdate:
            {
                const auto& currencyTask = static_cast<const CurrencyTask&>(*task);
                taskBinaryWriter.Write(static_cast<uint8_t>(currencyTask.Type()));
                taskBinaryWriter.Write(currencyTask.Value().New());
                taskBinaryWriter.Write(currencyTask.Value().Prev());
            }
            break;

        case Common::ETaskType::None:
        default:
            LOG.Error(ELogCategory::Zone, "직렬화할 줄 모르는 태스크 -- 빈 본문으로 나간다")
                .KV("TaskKind", task->Kind());
            break;
        }

        binaryWriter.WriteAt(lengthOffset, static_cast<uint32_t>(binaryWriter.Size() - payloadBegin));
    }

    return binaryWriter.MoveBuffer();
}
void ZoneUnitOfWork::SendToWorld(const std::span<const byte> stream) const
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

    Core::BinaryWriter binaryWriter;
    binaryWriter.Write(_ownerUnit->GetUnitId());
    binaryWriter.Write(GetRequestId());
    binaryWriter.WriteBytes(stream);
    worldSession->SendPacket(PacketId::Z2WUnitOfWorkStream, binaryWriter.GetBuffer());
}

void ZoneUnitOfWork::SendTaskResult(const int32_t errorCode, const std::span<const byte> stream) const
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

    Common::Z2CTaskResult packet;
    packet.errorCode = errorCode;
    packet.requestPacketId = _requestPacketId;
    packet.requestId = GetRequestId();
    packet.taskStream = stream;

    // Zone은 클라이언트와 직접 연결되지 않으므로 World를 거치는 봉투에 담아 보낸다.
    Common::SendRelay(worldSession, PacketId::Z2WRelay, clientSessionId, packet);
}
