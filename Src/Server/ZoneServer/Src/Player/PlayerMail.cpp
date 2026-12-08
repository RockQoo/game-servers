#include "pch.h"
#include "Player/PlayerMail.h"
#include "Player/CurrencyModel.h"
#include "Player/Player.h"
#include "Player/MailModel.h"
#include "Task/ZoneUnitOfWork.h"

#include "Zone/Zone.h"

#include "Server/Core/Src/Network/Session.h"
#include "Server/Core/Src/Network/SessionHolder.h"
#include "Server/Common/Src/ContentLimit.h"
#include "Server/Common/Src/TaskKind.h"
#include "Server/Common/Src/Packet/RelayEnvelope.h"
#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Common/Src/Packet/ZoneLinkPackets.h"
#include "Server/Common/Src/Packet/ZonePackets.h"

namespace
{
    // 받는 자리에서 끊는다: DB 로 갈 때 UTF-16 으로 바꾸며 잘못된 바이트가 대체 문자가 돼 메모리와 DB 값이 달라진다.
    [[nodiscard]] bool IsValidUtf8(const std::string& text)
    {
        return text.empty()
            || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
                                   nullptr, 0) > 0;
    }

    // 모델에 넣기 전에 끊는다: DB 컬럼(NVARCHAR)을 넘기면 SP 가 실패해 메모리에만 있는 우편이 된다.
    [[nodiscard]] bool IsMailTextTooLong(const std::string& title, const std::string& body)
    {
        return title.size() > Common::MailInfo::kMaxTitleBytes
            || body.size() > Common::MailInfo::kMaxBodyBytes;
    }

    // 존 이동이 시작된 뒤 온 요청은 거절하지 않고 World 로 되돌린다: World 가 같은 링크로 먼저 온 이동을 처리한 뒤 받아
    // 지금 있는 존으로 다시 넣는다. 거절하면 클라이언트가 결과를 못 받고 요청이 사라진다.
    void BounceToWorld(const PlayerContext& context)
    {
        const auto worldSession = context.zone.GetWorldLink().Get();
        if (!worldSession)
        {
            return;
        }

        LOG.Debug(ELogCategory::Zone, "존 이동 중 요청을 World 로 되돌림")
            .KV("PlayerId", context.player.GetPlayerId()).KV("PacketId", static_cast<uint16_t>(context.packetId));

        Common::SendPlayerStream(worldSession, PacketId::Z2WPlayerStream, context.player.GetPlayerId(),
                                 context.player.GetClientSessionId(), context.packetId, context.payload);
    }

    // 가격은 서버가 정한다: 요청 값은 클라이언트가 본 가격과 같은지 확인에만 쓴다(그대로 깎으면 0원 구매가 된다).
    constexpr int64_t kMailBuyPriceGold = 100;

    // 전제: durationSec 은 ZoneLimits::IsValidMailDuration 으로 걸러져 덧셈이 넘치지 않는다.
    [[nodiscard]] Common::MailInfo MakeMailInfo(std::string&& title, std::string&& body, const int64_t durationSec)
    {
        const auto nowUt = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();

        Common::MailInfo info{};
        info.title = std::move(title);
        info.body = std::move(body);
        info.sendUt = nowUt;
        info.endUt = nowUt + durationSec;
        return info;
    }
}

void PlayerMail::Register(PlayerPacketDispatcher& packetDispatcher)
{
    packetDispatcher.Register(&PlayerMail::HandleMailAdd);
    packetDispatcher.Register(&PlayerMail::HandleMailDel);
    packetDispatcher.Register(&PlayerMail::HandleMailBuy);
}

void PlayerMail::Init(Player& player, Common::W2ZEnterZone& packet)
{
    player.AddModel<MailModel>(std::move(packet.mails));
}

bool PlayerMail::HasTickWork(const Player& player, const UnitTickContext& context)
{
    return player.Get<MailModel>()->IsExpiryDue(context.nowUt);
}

void PlayerMail::Tick(Player& player, const UnitTickContext& context, ZoneUnitOfWork& unitOfWork)
{
    auto& mailBox = player.Get<MailModel>();

    // 먼저 미루고 작업 단위가 성공했을 때만(OnCommitted) 푼다: 실패하면 되돌린 우편이 다음 틱에도 만료라 50ms 마다 같은 실패를 되풀이하고,
    // 바이트 단계 실패는 소멸자에서야 정해져 여기서 HasError 로 풀면 안 된다. 재현: ZoneFlowMailExpireTest.TaskWriteExceptionPostponesTheRetry
    // 한 틱 통 수를 끊는 이유는 kMaxMailTasksPerUnitOfWork(ContentLimit.h). 조회와 삭제도 같은 잠금 안이다(RemoveExpiredMails 주석).
    // 한계: 스트림은 잠금을 놓은 뒤 보내 BASIC 이 막 추가한 우편의 삭제가 World 에 먼저 닿아 거절될 수 있다(다음 입장 때 다시 와 곧 만료된다).
    auto errorCode = mailBox.WLock()->PostponeAndRemoveExpiredMails(context.nowUt, Common::kMaxMailTasksPerUnitOfWork, unitOfWork);
    if (errorCode == EErrorCode::Success && context.zone != nullptr)
    {
        errorCode = context.zone->NotifyMailExpireForTest(player.GetUnitId());   // 테스트 훅(제품은 빈 함수 검사 한 번)
    }
    if (errorCode != EErrorCode::Success)
    {
        unitOfWork.SetError(errorCode);
    }

    unitOfWork.OnCommitted([&mailBox] { mailBox.WLock()->ClearExpiryRetry(); });
}

void PlayerMail::Rollback(Player& player, const Core::ITask& task, Core::RollbackUnitOfWork& sink)
{
    auto& mailBox = player.Get<MailModel>();
    switch (static_cast<Common::ETaskType>(task.Kind()))
    {
    case Common::ETaskType::MailAdd:
        {
            const auto& info = static_cast<const Common::MailAddTask&>(task).Value().New();
            if (const auto errorCode = mailBox.WLock()->RemoveMail(info.mailId, sink, false);
                errorCode != EErrorCode::Success)
            {
                LOG.Error(ELogCategory::Zone, "우편 추가 롤백 실패 -- 메모리와 DB가 어긋난다")
                    .KV("MailId", info.mailId).KV("ErrorCode", static_cast<int32_t>(errorCode));
            }
        }
        break;

    case Common::ETaskType::MailDel:
        {
            // mailId 까지 그대로 되살려야 해서 AddMail(새 id)이 아니라 InsertMail 이다.
            const auto& info = static_cast<const Common::MailDelTask&>(task).Value().Prev();
            if (const auto errorCode = mailBox.WLock()->InsertMail(info, sink);
                errorCode != EErrorCode::Success)
            {
                LOG.Error(ELogCategory::Zone, "우편 삭제 롤백 실패 -- 지워진 우편이 되살아나지 못했다")
                    .KV("MailId", info.mailId).KV("ErrorCode", static_cast<int32_t>(errorCode));
            }
        }
        break;

    default:
        LOG.Error(ELogCategory::Zone, "되돌릴 줄 모르는 태스크 -- 메모리와 DB가 어긋난다")
            .KV("TaskKind", task.Kind());
        break;
    }
}

void PlayerMail::OutSnapshot(const Player& player, Common::Z2CPlayerSnapshot& snapshot)
{
    snapshot.mails = player.Get<MailModel>()->Snapshot();
}

void PlayerMail::HandleMailAdd(const PlayerContext& context, Common::C2ZMailAdd&& packet)
{
    ZoneUnitOfWork unitOfWork(packet, &context.player);

    if (unitOfWork.IsFrozen())
    {
        BounceToWorld(context);
        return;
    }

    auto& mailBox = context.player.Get<MailModel>();

    if (IsMailTextTooLong(packet.title, packet.body))
    {
        unitOfWork.SetError(EErrorCode::MailTextTooLong);
        return;
    }

    if (!IsValidUtf8(packet.title) || !IsValidUtf8(packet.body))
    {
        unitOfWork.SetError(EErrorCode::MailInvalidText);
        return;
    }

    if (!context.zone.GetLimits().IsValidMailDuration(packet.durationSec))
    {
        unitOfWork.SetError(EErrorCode::MailInvalidDuration);
        return;
    }

    if (const auto errorCode = mailBox.WLock()->AddMail(
            MakeMailInfo(std::move(packet.title), std::move(packet.body), packet.durationSec),
            context.zone.GetLimits().maxMailCount, unitOfWork);
        errorCode != EErrorCode::Success)
    {
        unitOfWork.SetError(errorCode);
        return;
    }
}

void PlayerMail::HandleMailDel(const PlayerContext& context, const Common::C2ZMailDel& packet)
{
    ZoneUnitOfWork unitOfWork(packet, &context.player);

    if (unitOfWork.IsFrozen())
    {
        BounceToWorld(context);
        return;
    }

    auto& mailBox = context.player.Get<MailModel>();

    if (const auto errorCode = mailBox.WLock()->RemoveMail(packet.mailId, unitOfWork, false);
        errorCode != EErrorCode::Success)
    {
        unitOfWork.SetError(errorCode);
        return;
    }
}

void PlayerMail::HandleMailBuy(const PlayerContext& context, Common::C2ZMailBuy&& packet)
{
    ZoneUnitOfWork unitOfWork(packet, &context.player);

    if (unitOfWork.IsFrozen())
    {
        BounceToWorld(context);
        return;
    }

    auto& mailBox = context.player.Get<MailModel>();

    if (IsMailTextTooLong(packet.title, packet.body))
    {
        unitOfWork.SetError(EErrorCode::MailTextTooLong);
        return;
    }

    if (!IsValidUtf8(packet.title) || !IsValidUtf8(packet.body))
    {
        unitOfWork.SetError(EErrorCode::MailInvalidText);
        return;
    }

    if (!context.zone.GetLimits().IsValidMailDuration(packet.durationSec))
    {
        unitOfWork.SetError(EErrorCode::MailInvalidDuration);
        return;
    }

    if (packet.price != kMailBuyPriceGold)
    {
        unitOfWork.SetError(EErrorCode::MailPriceMismatch);
        return;
    }

    // 우편을 먼저 넣고 골드를 나중에 깎는다: 잔액 부족이면 들어간 우편을 되돌리는 역순 롤백 길이다(MailPurchaseTest).
    if (const auto errorCode = mailBox.WLock()->AddMail(
            MakeMailInfo(std::move(packet.title), std::move(packet.body), packet.durationSec),
            context.zone.GetLimits().maxMailCount, unitOfWork);
        errorCode != EErrorCode::Success)
    {
        unitOfWork.SetError(errorCode);
        return;
    }

    if (const auto errorCode = context.player.Get<CurrencyModel>().DecCurrency(
            ECurrencyType::Gold, kMailBuyPriceGold, unitOfWork);
        errorCode != EErrorCode::Success)
    {
        unitOfWork.SetError(errorCode);
        return;
    }
}
