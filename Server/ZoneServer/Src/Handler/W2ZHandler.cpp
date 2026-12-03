#include "pch.h"
#include "Handler/W2ZHandler.h"

#include "Processor/ProcessorIds.h"
#include "Processor/ZoneMsg.h"

#include "Server/Core/Src/Network/Session.h"
#include "Server/Core/Src/Pipeline/ProducerHolder.h"
#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Common/Src/Packet/ZoneLinkPackets.h"

W2ZHandler::W2ZHandler(const ZoneDef& def, Core::SessionHolder& worldLink)
    : _def(def)
    , _worldLink(worldLink)
{
}

void W2ZHandler::OnSessionOpened(const Core::Session::SPtr& session)
{
    _worldLink.Set(session);

    // **이 연결은 이 존 하나만 등록한다.** World 는 담당 사각형만 보고 라우팅하므로 존
    // 배치 규칙(격자든 CSV든)을 알 필요가 없다.
    Common::Z2WZoneRegister registerPacket{};
    registerPacket.zoneId = _def.zoneId;
    registerPacket.channel = _def.channel;
    registerPacket.xMin = _def.xMin;
    registerPacket.xMax = _def.xMax;
    registerPacket.yMin = _def.yMin;
    registerPacket.yMax = _def.yMax;
    Common::SendPacket(session, registerPacket);

    LOG.Info(ELogCategory::Zone, "World 연결 성공, 존 등록")
        .KV("ZoneId", _def.zoneId).KV("Channel", _def.channel)
        .KV("XMin", _def.xMin).KV("XMax", _def.xMax)
        .KV("YMin", _def.yMin).KV("YMax", _def.yMax);
}

void W2ZHandler::OnPacket(const Core::Session::SPtr& session,
                          const Core::PacketHeader& header,
                          const std::span<const byte> payload)
{
    // 여기는 I/O 스레드다. **payload 는 이 함수가 끝나면 재사용되는 버퍼**라 복사해서 넘긴다.
    const auto target = Ids().ZoneTarget(_def.zoneId);

    // **LB 의 주인은 이 링크가 맡은 zoneId 다.** 링크 하나가 존 하나를 맡으므로 링크 단위로
    // 순서가 지켜지는 것은 같다. 세션 id 로 두면 안 된다 -- Connector 마다 세션 id 를 1부터
    // 따로 세서, 존마다 연 링크가 모두 같은 id 를 갖고 같은 LB 레인 하나에 몰린다.
    Core::PushMsg<Core::EProducerType::Lb>(
        EZoneMsg::OnRecvStream, target.lb, Core::OwnerId{static_cast<int64_t>(_def.zoneId.Value())},
        RecvStreamBody{session, static_cast<PacketId>(header.id),
                       std::vector<byte>(payload.begin(), payload.end())});
}

void W2ZHandler::OnClosed(const Core::Session::SPtr& /*session*/, const std::error_code& reason)
{
    _worldLink.Clear();
    LOG.Warning(ELogCategory::Zone, "World 연결 끊김")
        .KV("ZoneId", _def.zoneId).KV("Message", reason.message());
}
