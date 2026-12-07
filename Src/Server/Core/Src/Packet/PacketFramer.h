#pragma once

#include "Server/Core/Src/Base/CoreErrorCode.h"
#include "Server/Core/Src/Base/CoreException.h"
#include "Server/Core/Src/Packet/PacketHeader.h"
#include "Server/Core/Src/Metrics/AllocCounters.h"

namespace Core
{
    // [헤더 + 페이로드] 프레임을 만든다. Session::SendPacket 과 미리 프레임을 묶어 보내는 쪽(Zone 팬아웃 함)이
    // 같은 로직을 쓰도록 여기 하나로 모아뒀다 -- 프레임 포맷이 바뀌면 이 함수만 고치면 된다.
    //
    // **상한을 여기서 막는다.** maxBodySize 는 그 프레임을 실을 연결의 보내기 상한(PacketLimits::maxSendBody)이다.
    // 넘는 본문을 보내면 받는 쪽 PacketBuffer 가 예외를 던져 연결을 끊는데, 서버 간 링크는 재연결이 없어서
    // 거기서 끝난다. **보내는 쪽에서 막는 편이 훨씬 싸다**: 여기서 던지면 원인이 보내는 코드에 남는다.
    // 길이 필드가 uint32 라 상한(uint32)을 넘지 않은 크기는 캐스팅해도 값이 잘리지 않는다.
    //
    // **AppendFrame 은 out 뒤에 이어 쓴다** -- 프레임 여러 개를 한 덩어리로 보내는 쪽(ZoneUnitOfWork 의 World 스트림 + 클라이언트 결과)이
    // 전체 크기로 한 번 reserve 하고 이어 쓰면 프레임마다 버퍼를 따로 만들어 다시 붙이는 할당·복사가 없다(재리뷰 2회 C1-03).
    // **어떤 예외든(상한 초과, 할당 실패) out 은 그대로다**(강한 보장) -- 프레임 크기만큼 resize 한 번(실패하면 그대로) 뒤 memcpy 로 채우므로
    // 헤더만 붙은 반쪽 프레임이 남지 않는다(재리뷰 3회 C1-01, FramingTest AllocationFailureLeavesTheBufferAlone).
    inline void AppendFrame(std::vector<byte>& out, const uint16_t packetId, const std::span<const byte> payload,
                            const uint32_t maxBodySize)
    {
        if (payload.size() > maxBodySize)
        {
            throw CoreException(ECoreErrorCode::PacketTooLarge,
                                "BuildFrame: 본문이 보내기 상한(maxSendBody)을 넘는다");
        }

        PacketHeader header{};
        header.bodySize = static_cast<uint32_t>(payload.size());
        header.id = packetId;

        const auto offset = out.size();
        out.resize(offset + PacketHeader::HeaderSize() + payload.size());
        std::memcpy(out.data() + offset, &header, PacketHeader::HeaderSize());
        if (!payload.empty())
        {
            std::memcpy(out.data() + offset + PacketHeader::HeaderSize(), payload.data(), payload.size());
        }
    }

    [[nodiscard]] inline std::vector<byte> BuildFrame(const uint16_t packetId,
                                                      const std::span<const byte> payload,
                                                      const uint32_t maxBodySize)
    {
        CountAlloc(EAllocSite::SendFrame);   // 부하 지표(켰을 때만): 프레임 하나 = vector 하나
        std::vector<byte> frame;
        frame.reserve(PacketHeader::HeaderSize() + payload.size());
        AppendFrame(frame, packetId, payload, maxBodySize);
        return frame;
    }

    // 패킷 id enum을 그대로 받는 오버로드. Session::SendPacket과 같은 이유로 둔다 --
    // 호출부에서 static_cast<uint16_t>를 반복하지 않게 하되, Core는 어떤 enum인지 모른다.
    template <typename TPacketId> requires std::is_enum_v<TPacketId>
    [[nodiscard]] inline std::vector<byte> BuildFrame(const TPacketId packetId,
                                                      const std::span<const byte> payload,
                                                      const uint32_t maxBodySize)
    {
        return BuildFrame(static_cast<uint16_t>(packetId), payload, maxBodySize);
    }

    template <typename TPacketId> requires std::is_enum_v<TPacketId>
    inline void AppendFrame(std::vector<byte>& out, const TPacketId packetId, const std::span<const byte> payload,
                            const uint32_t maxBodySize)
    {
        AppendFrame(out, static_cast<uint16_t>(packetId), payload, maxBodySize);
    }

    // 프레임 여러 개를 이어 붙인 덩어리가 프레임 경계에 딱 맞고, 본문이 모두 maxBodySize 이하인가.
    // 미리 만든 프레임을 그대로 보내는 길(Session::SendFrames)이 소켓에 쓰기 전에 본다 -- 헤더만 건너뛰며 읽으므로 싸다.
    [[nodiscard]] inline bool FramesFitLimit(const std::span<const byte> frames, const uint32_t maxBodySize) noexcept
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
