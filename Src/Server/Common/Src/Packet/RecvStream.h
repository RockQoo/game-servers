#pragma once

#include "Server/Common/Src/PacketId.h"

#include "Server/Core/Src/Network/Session.h"
#include "Server/Core/Src/Packet/PacketHeader.h"
#include "Server/Core/Src/Pipeline/ProducerHolder.h"

// 서버 링크 핸들러(I/O 워커 스레드)가 받은 프레임을 레인으로 넘기는 모양. World·Zone 이 같이 쓴다.
namespace Common
{
    // 세션을 shared_ptr 로 들어 메시지가 큐에 있는 동안 그 연결이 죽지 않는다.
    struct RecvStreamBody final
    {
        Core::Session::SPtr session;
        PacketId packetId{};
        std::vector<byte> payloadBytes;
    };

    // 바이트 복사 말고는 하지 않는다: 이 소켓의 수신이 그 I/O 스레드로 직렬화되므로 여기서 들여다보면 그만큼 수신이 밀린다.
    // payloadBytes 는 핸들러가 끝나면 재사용되는 버퍼라 복사해서 넘긴다.
    template <Core::EProducerType kLane, typename TMsgId>
    void PushRecvStream(const TMsgId msgType, const Core::ProcessorId target, const Core::OwnerId owner,
                        const Core::Session::SPtr& session, const Core::PacketHeader& header,
                        const std::span<const byte> payloadBytes)
    {
        Core::PushMsg<kLane>(msgType, target, owner,
                             RecvStreamBody{session, static_cast<PacketId>(header.id),
                                            std::vector<byte>(payloadBytes.begin(), payloadBytes.end())});
    }
}

using Common::RecvStreamBody;
