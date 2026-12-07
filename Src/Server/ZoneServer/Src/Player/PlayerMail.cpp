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
    // 제목/본문 길이. **DB 컬럼(NVARCHAR)과 짝이고**, 넘기면 SP가 "String or binary data
    // would be truncated"로 실패한다 -- 메모리에는 들어갔는데 DB에는 없는 상태가 된다.
    // 그래서 모델에 넣기 전에 여기서 끊는다.
    // **올바른 UTF-8 인가.** DB 로 갈 때 UTF-16 으로 바꾸는데, 잘못된 바이트는 대체 문자로 바뀌어 메모리와
    // DB 의 값이 달라진다(재접속하면 다른 글자가 보인다). 그래서 받는 자리에서 끊는다.
    [[nodiscard]] bool IsValidUtf8(const std::string& text)
    {
        return text.empty()
            || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
                                   nullptr, 0) > 0;
    }

    [[nodiscard]] bool IsMailTextTooLong(const std::string& title, const std::string& body)
    {
        return title.size() > Common::MailInfo::kMaxTitleBytes
            || body.size() > Common::MailInfo::kMaxBodyBytes;
    }

    // 우편 하나를 만든다. Add와 Buy가 같은 본문을 쓰므로 한 곳에 모았다 -- 만료 시각
    // 계산이 갈리면 "산 우편만 안 사라진다" 같은 증상이 된다.
    // durationSec 은 부르기 전에 ZoneLimits::IsValidMailDuration(zone.cfg mail.duration_*)으로 걸러져 덧셈이 넘치지 않는다.
    // **존 이동이 시작된 뒤 도착한 요청은 거절하지 않고 World 로 되돌려 보낸다.** World 는 같은
    // 링크로 먼저 온 이동 요청을 처리한 뒤 이것을 받으므로, 그 사람이 지금 있는 존(도착한 존,
    // 또는 되돌려진 원래 존)으로 다시 넣는다. 거절하면 클라이언트는 결과를 받지 못하고
    // 요청이 사라진다. 퇴장 중이면 World 가 버린다(접속이 끊긴 사람이다).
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

    // 우편 한 통의 값(골드). **가격은 서버가 정한다** -- 요청에 실린 값은 클라이언트가 본 가격과
    // 같은지 확인하는 데만 쓴다. 요청 값을 그대로 깎으면 0원 구매가 된다.
    constexpr int64_t kMailBuyPriceGold = 100;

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
    // 패킷은 디스패처가 해석한 임시 객체라 우편 목록을 복사하지 않고 옮겨 간다.
    player.AddModel<MailModel>(std::move(packet.mails));
}

bool PlayerMail::HasTickWork(const Player& player, const UnitTickContext& context)
{
    return player.Get<MailModel>()->IsExpiryDue(context.nowUt);
}

void PlayerMail::Tick(Player& player, const UnitTickContext& context, ZoneUnitOfWork& unitOfWork)
{
    auto& mailBox = player.Get<MailModel>();

    // **실패하면 되돌린 우편이 다음 틱에도 만료라 50ms 마다 같은 실패를 되풀이한다**(3차 리뷰 C1-02, ZoneFlowMailExpireTest).
    // 그래서 먼저 미뤄 두고 **작업 단위가 성공으로 끝났을 때만** 푼다 -- 예외로 빠져도(소멸자가 되돌린다) 미룬 것이 남는다. 미루기와 지우기는
    // 묶음 함수 하나로 쓰기 잠금 한 번이다(리뷰 C1-04). 푸는 것은 소멸자의 성공 판정 뒤(ZoneUnitOfWork::OnCommitted)다 -- 태스크 바이트 단계
    // 실패(TaskWriteFailed)는 이 함수가 끝난 뒤 소멸자에서야 정해져서, 여기서 HasError 만 보고 풀면 되돌린 우편을 같은 초의 다음 틱에 다시
    // 지웠다(재리뷰 버그 2026-12-07, ZoneFlowMailExpireTest.TaskWriteExceptionPostponesTheRetry).
    //
    // **한 틱에 지우는 통 수를 끊는다.** 삭제 태스크는 지워진 우편 전체(제목·본문)를 싣기
    // 때문에, 한꺼번에 담으면 몇 통만으로 프레임 상한을 넘어 작업 단위가 롤백되고(TaskWriteFailed)
    // 같은 묶음이 매번 실패해 만료가 진행되지 않는다(ContentLimit.h). 남은 것은 다음 틱에도 만료 상태라 거기서 이어서 지운다.
    //
    // 조회와 삭제도 같은 잠금 안이다(RemoveExpiredMails 주석).
    // 알려진 경합(설계 한계): 이 잠금은 모델 변경까지만 지키고, 변경 스트림은 UnitOfWork
    // 소멸자가 잠금을 놓은 뒤 보낸다. BASIC 이 같은 우편을 막 추가한 직후라면 World 가 추가보다
    // 삭제를 먼저 받아 삭제 스트림을 거절할 수 있다. 다음 입장 때 그 우편이 다시 실려 와
    // 곧바로 만료되므로 영구적으로 갈라지지는 않는다. 유효 기간 하한(1초)이 이 창을 좁힌다.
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
            // 추가를 되돌리는 건 삭제다. New의 mailId를 지운다.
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
            // 삭제를 되돌리려면 mailId까지 그대로 복원해야 해서 AddMail(서버가 id를
            // 새로 배정)이 아니라 InsertMail(id 지정)을 쓴다. Prev가 지워진 원본이다.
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
    // 스코프를 벗어나는 순간 소멸자가 결말을 낸다 -- 성공이면 World와 클라이언트로 전송,
    // 실패면 역순 롤백. 별도의 커밋 호출이 없다.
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

    // 우편을 **먼저** 넣고 골드를 나중에 깎는 순서가 중요하다 -- 잔액이 부족하면 이미
    // 들어간 우편을 되돌려야 하고, 그게 이 프로젝트에서 역순 롤백이 실제로 밟히는
    // 유일한 경로다(단일 모델 요청은 실패 시점에 되돌릴 것이 없다).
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
