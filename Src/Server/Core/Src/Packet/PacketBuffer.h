#pragma once

#include "Server/Core/Src/Packet/PacketHeader.h"

namespace Core
{
    // 스트림 재조립 버퍼: TCP는 메시지 경계가 아니라 바이트 스트림만 보장하므로, 들어오는
    // 바이트를 여기에 계속 쌓아두고 [헤더 + 본문]이 온전히 도착했을 때만 패킷을 꺼낸다.
    class PacketBuffer
    {
    public:
        // maxBodySize = 받을 수 있는 본문 크기 상한(PacketLimits::maxReceiveBody). 연결마다 다르다.
        explicit PacketBuffer(const uint32_t maxBodySize) noexcept : _maxBodySize(maxBodySize) {}

        void Append(std::span<const byte> data);

        // 완전한 패킷이 있으면 꺼낸다. 헤더가 생성자에서 받은 상한을 넘는 본문 크기를 주장하면 본문을 기다리지 않고
        // CoreException(ECoreErrorCode::PacketTooLarge)을 던진다(손상되었거나 악의적인 스트림으로부터 보호).
        // 버퍼는 실제로 받은 바이트만큼만 자라므로, 거짓 길이 하나로 큰 메모리를 잡게 할 수 없다.
        // 실제 큰 프레임으로 64KB 를 넘게 자란 버퍼는 다 비면 놓으므로, 큰 프레임 하나로 연결마다 메모리를 계속 쥐게 할 수도 없다.
        [[nodiscard]] bool TryExtract(PacketHeader& outHeader, std::vector<byte>& outPayload);

        // 지금 잡고 있는 메모리(바이트, 시험·계측용).
        [[nodiscard]] size_t Capacity() const noexcept { return _buffer.capacity(); }

    private:
        void Compact();

        // 다 비었을 때 버퍼가 이보다 크면 놓는다(PacketBuffer.cpp Compact).
        static constexpr size_t kShrinkAbove = 64 * 1024;

        const uint32_t _maxBodySize;
        std::vector<byte> _buffer;
        size_t _readPos{0};
        size_t _writePos{0};
    };
}
