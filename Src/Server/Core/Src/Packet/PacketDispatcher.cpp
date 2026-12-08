#include "pch.h"
#include "Server/Core/Src/Packet/PacketDispatcher.h"

namespace Core
{
    // 이 한 줄 때문에 .cpp 가 있다: 헤더에서 Core LogCategory.h 를 include 하면 소비자 프로젝트의 전역
    // ELogCategory(Common 것)와 using 이 둘이 되어 소비자의 `ELogCategory::Zone` 들이 모호해진다.
    void LogParseFailure(const uint16_t packetId, const size_t payloadBytes)
    {
        LOG.Warning(ELogCategory::Packet, "페이로드 형식이 맞지 않아 버린다")
            .KV("PacketId", packetId)
            .KV("PayloadBytes", payloadBytes);
    }
}
