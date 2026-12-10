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

    // 존 하나만 등록한다: World 는 담당 사각형만 보고 라우팅해 존 배치 규칙을 몰라도 된다.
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
    // payload 는 이 함수가 끝나면 재사용되는 버퍼라 복사해서 넘긴다.
    const auto target = Ids().ZoneTarget(_def.zoneId);

    // 주인을 세션 id 로 두면 안 된다: Connector 마다 세션 id 를 1부터 따로 세서 모든 존 링크가 LB 레인 하나에 몰린다.
    Core::PushMsg<Core::EProducerType::Lb>(
        EZoneMsg::OnRecvStream, target.lb, Core::OwnerId{static_cast<int64_t>(_def.zoneId.Value())},
        RecvStreamBody{session, static_cast<PacketId>(header.id),
                       std::vector<byte>(payload.begin(), payload.end())});
}

void W2ZHandler::OnClosed(const Core::Session::SPtr& /*session*/, const std::error_code& reason)
{
    _worldLink.Clear();
    if (Core::IsClosedLocally(reason))
    {
        LOG.Info(ELogCategory::Zone, "World 연결 닫음").KV("ZoneId", _def.zoneId);
        return;
    }
    LOG.Warning(ELogCategory::Zone, "World 연결 끊김")
        .KV("ZoneId", _def.zoneId).KV("Message", reason.message());
}
