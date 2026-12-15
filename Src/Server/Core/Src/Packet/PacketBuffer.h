#pragma once

#include "Server/Core/Src/Packet/PacketHeader.h"

namespace Core
{
    class PacketBuffer
    {
    public:
        // PacketLimits::maxReceiveBody, 연결마다 다르다.
        explicit PacketBuffer(const uint32_t maxBodySize) noexcept : _maxBodySize(maxBodySize) {}

        // Session::kReceiveBufferSize 가 이 값을 쓴다. 더 큰 조각도 받지만 그때는 한 번 더 자랄 수 있다.
        static constexpr size_t kMaxChunkBytes = 4096;

        void Append(std::span<const byte> data);

        // 헤더가 상한을 넘는 본문 크기를 말하면 본문을 기다리지 않고 CoreException(PacketTooLarge)을 던진다.
        // 전제: 조각 ≤ kMaxChunkBytes, 다음 Append 전에 false 가 나올 때까지 다 꺼낸다 -- 그래야 최악이 6 + 받기 상한 +
        // kMaxChunkBytes(재현: PacketBufferTest.WorstCaseCapacityIsTheLimitPlusOneChunk). 함정: 상한 안 길이의
        // 헤더만으로 그 크기를 잡게 할 수 있다. 프레임을 전혀 안 보내는 연결은 서버 KeepAlive 가 끊지만, 패킷을 계속
        // 보내며 1바이트를 남기는 연결은 여전히 놓지 않는다.
        [[nodiscard]] bool TryExtract(PacketHeader& outHeader, std::vector<byte>& outPayloadBytes);

        // 시험·계측용.
        [[nodiscard]] size_t Capacity() const noexcept { return _bytes.capacity(); }

        // 시험용.
        [[nodiscard]] size_t BufferedBytes() const noexcept { return _writePos - _readPos; }

    private:
        void Compact();

        void MakeRoom(std::span<const byte> incomingBytes);

        // (쌓인 바이트 + 들어온 조각)의 offset 위치에서 시작하는 프레임 헤더가 다 있으면 본문 크기를 돌려준다.
        [[nodiscard]] std::optional<uint32_t> PeekBodySize(size_t offset,
                                                           std::span<const byte> incomingBytes) const noexcept;

        // 다 비었을 때 버퍼가 이보다 크면 놓는다.
        static constexpr size_t kShrinkAbove = 64 * 1024;

        const uint32_t _maxBodySize;
        std::vector<byte> _bytes;
        size_t _readPos{0};
        size_t _writePos{0};
    };
}
