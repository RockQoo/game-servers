#pragma once

#include "Server/Core/Src/Base/CoreErrorCode.h"
#include "Server/Core/Src/Base/CoreException.h"
#include "Server/Core/Src/Packet/PacketHeader.h"
#include "Server/Core/Src/Metrics/AllocCounters.h"

namespace Core
{
    // 보내기 상한을 여기서 막는다: 넘으면 받는 쪽 PacketBuffer 가 끊는데 서버 간 링크는 재연결이 없다(여기서 던지면 원인이 보내는 코드에 남는다).
    // 어떤 예외든(상한 초과, 할당 실패) outBytes 은 그대로다(강한 보장): resize 한 번 뒤 memcpy 라 반쪽 프레임이 남지 않는다.
    // 재현: AppendFrameTest.AllocationFailureLeavesTheBufferAlone
    inline void AppendFrame(std::vector<byte>& outBytes, const uint16_t packetId,
                            const std::span<const byte> payloadBytes, const uint32_t maxBodySize)
    {
        if (payloadBytes.size() > maxBodySize)
        {
            throw CoreException(ECoreErrorCode::PacketTooLarge,
                                "BuildFrame: 본문이 보내기 상한(maxSendBody)을 넘는다");
        }

        PacketHeader header{};
        header.bodySize = static_cast<uint32_t>(payloadBytes.size());
        header.id = packetId;

        const auto offset = outBytes.size();
        outBytes.resize(offset + PacketHeader::HeaderSize() + payloadBytes.size());
        std::memcpy(outBytes.data() + offset, &header, PacketHeader::HeaderSize());
        if (!payloadBytes.empty())
        {
            std::memcpy(outBytes.data() + offset + PacketHeader::HeaderSize(), payloadBytes.data(),
                        payloadBytes.size());
        }
    }

    [[nodiscard]] inline std::vector<byte> BuildFrame(const uint16_t packetId,
                                                      const std::span<const byte> payloadBytes,
                                                      const uint32_t maxBodySize)
    {
        // 부하 지표(켰을 때만): 프레임 하나 = vector 하나
        CountAlloc(EAllocSite::SendFrame);
        std::vector<byte> frameBytes;
        frameBytes.reserve(PacketHeader::HeaderSize() + payloadBytes.size());
        AppendFrame(frameBytes, packetId, payloadBytes, maxBodySize);
        return frameBytes;
    }

    template <typename TPacketId> requires std::is_enum_v<TPacketId>
    [[nodiscard]] inline std::vector<byte> BuildFrame(const TPacketId packetId,
                                                      const std::span<const byte> payloadBytes,
                                                      const uint32_t maxBodySize)
    {
        return BuildFrame(static_cast<uint16_t>(packetId), payloadBytes, maxBodySize);
    }

    template <typename TPacketId> requires std::is_enum_v<TPacketId>
    inline void AppendFrame(std::vector<byte>& outBytes, const TPacketId packetId,
                            const std::span<const byte> payloadBytes, const uint32_t maxBodySize)
    {
        AppendFrame(outBytes, static_cast<uint16_t>(packetId), payloadBytes, maxBodySize);
    }

    // 덩어리가 프레임 경계에 딱 맞고 본문이 모두 상한 이하인가(헤더만 건너뛰며 읽는다).
    [[nodiscard]] inline bool IsFramedWithinLimit(const std::span<const byte> frames,
                                                  const uint32_t maxBodySize) noexcept
    {
        size_t offset = 0;
        while (offset < frames.size())
        {
            if (frames.size() - offset < PacketHeader::HeaderSize())
            {
                return false;
            }
            PacketHeader header{};
            std::memcpy(&header, frames.data() + offset, PacketHeader::HeaderSize());
            if (header.bodySize > maxBodySize || frames.size() - offset - PacketHeader::HeaderSize() < header.bodySize)
            {
                return false;
            }
            offset += PacketHeader::HeaderSize() + header.bodySize;
        }
        return true;
    }
}
