#include "pch.h"
#include "Player/PlayerMail.h"
#include "Player/Player.h"
#include "Player/MailModel.h"
#include "Task/ZoneUnitOfWork.h"

#include "Zone/Zone.h"

#include "Server/Core/Src/Network/Session.h"
#include "Server/Core/Src/Network/SessionHolder.h"
#include "Server/Common/Src/ContentLimit.h"
#include "Server/Common/Src/Packet/RelayEnvelope.h"
#include "Server/Common/Src/Packet/Wire.h"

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
        return title.size() > Common::kMaxMailTitleBytes
            || body.size() > Common::kMaxMailBodyBytes;
    }

    // 우편 하나를 만든다. Add와 Buy가 같은 본문을 쓰므로 한 곳에 모았다 -- 만료 시각
    // 계산이 갈리면 "산 우편만 안 사라진다" 같은 증상이 된다.
    // durationSec 은 부르기 전에 Common::IsValidMailDuration 으로 걸러져 덧셈이 넘치지 않는다.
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

        worldSession->SendPacket(PacketId::Z2WBouncedClientPacket,
                                 Common::WrapPlayerStream(context.player.GetPlayerId().Value(),
                                                          static_cast<uint64_t>(context.player.GetClientSessionId()),
                                                          static_cast<uint16_t>(context.packetId), context.payload));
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

    const auto& mailBox = context.player.GetMailBox();
    if (!mailBox)
    {
        unitOfWork.SetError(EErrorCode::MailBoxNotFound);
        return;
    }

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

    if (!Common::IsValidMailDuration(packet.durationSec))
    {
        unitOfWork.SetError(EErrorCode::MailInvalidDuration);
        return;
    }

    if (const auto errorCode = mailBox->WLock()->AddMail(
            MakeMailInfo(std::move(packet.title), std::move(packet.body), packet.durationSec), unitOfWork);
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

    const auto& mailBox = context.player.GetMailBox();
    if (!mailBox)
    {
        unitOfWork.SetError(EErrorCode::MailBoxNotFound);
        return;
    }

    if (const auto errorCode = mailBox->WLock()->RemoveMail(packet.mailId, unitOfWork, false);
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

    const auto& mailBox = context.player.GetMailBox();
    if (!mailBox)
    {
        unitOfWork.SetError(EErrorCode::MailBoxNotFound);
        return;
    }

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

    if (!Common::IsValidMailDuration(packet.durationSec))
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
    if (const auto errorCode = mailBox->WLock()->AddMail(
            MakeMailInfo(std::move(packet.title), std::move(packet.body), packet.durationSec), unitOfWork);
        errorCode != EErrorCode::Success)
    {
        unitOfWork.SetError(errorCode);
        return;
    }

    if (const auto errorCode = context.player.GetWallet().DecCurrency(
            ECurrencyType::Gold, kMailBuyPriceGold, unitOfWork);
        errorCode != EErrorCode::Success)
    {
        unitOfWork.SetError(errorCode);
        return;
    }
}
