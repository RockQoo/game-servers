#include "pch.h"
#include "Server/Core/Src/Packet/PacketBuffer.h"

#include "Server/Core/Src/Base/CoreException.h"

namespace Core
{
    void PacketBuffer::Append(const std::span<const byte> data)
    {
        if (_writePos + data.size() > _bytes.size())
        {
            MakeRoom(data);
        }

        std::memcpy(_bytes.data() + _writePos, data.data(), data.size());
        _writePos += data.size();
    }

    std::optional<uint32_t> PacketBuffer::PeekBodySize(const size_t offset,
                                                       const std::span<const byte> incomingBytes) const noexcept
    {
        // 헤더는 이미 쌓인 바이트와 이번에 들어온 바이트에 걸쳐 있을 수 있다. offset 은 쌓인 바이트 맨 앞(_readPos)에서 센다.
        const auto filled = _writePos - _readPos;
        if (offset + PacketHeader::HeaderSize() > filled + incomingBytes.size())
        {
            return std::nullopt;
        }

        std::array<byte, sizeof(PacketHeader)> bytes{};
        const auto fromBuffer = offset < filled ? std::min(filled - offset, bytes.size()) : size_t{0};
        if (fromBuffer > 0)
        {
            std::memcpy(bytes.data(), _bytes.data() + _readPos + offset, fromBuffer);
        }
        if (fromBuffer < bytes.size())
        {
            std::memcpy(bytes.data() + fromBuffer, incomingBytes.data() + (offset + fromBuffer - filled),
                        bytes.size() - fromBuffer);
        }
        PacketHeader header{};
        std::memcpy(&header, bytes.data(), sizeof(header));
        return header.bodySize;
    }

    void PacketBuffer::MakeRoom(const std::span<const byte> incomingBytes)
    {
        const auto filled = _writePos - _readPos;
        const auto required = filled + incomingBytes.size();

        if (required <= _bytes.size())
        {
            // 크기가 0 이 아닌 버퍼라 data() 는 null 이 아니다
            std::memmove(_bytes.data(), _bytes.data() + _readPos, filled);
            _readPos = 0;
            _writePos = filled;
            return;
        }

        // 기다리는 프레임이 있으면 그 끝 + 조각 최대로 한 번에 키운다(4KB 조각마다 두 배면 1MB 프레임에 재할당 9번). 여유를 이번 조각이 아니라
        // 조각 최대로 잡아야 끝 조각에 다음 프레임 바이트가 붙어 와도 다시 안 키운다. 기다리는 프레임은 맨 앞이 아닐 수 있어 헤더를 따라 찾는다.
        // 상한(헤더 + 받기 상한 + 조각)은 넘지 않는다: 쌓인 바이트는 늘 덜 온 프레임 하나이고, 상한 넘는 길이는 TryExtract 가 먼저 끊는다.
        const auto maxCapacity = PacketHeader::HeaderSize() + size_t{_maxBodySize} + kMaxChunkBytes;
        auto newSize = std::max(required, std::min(_bytes.size() * 2, maxCapacity));
        size_t frameStart = 0;
        while (const auto bodySize = PeekBodySize(frameStart, incomingBytes))
        {
            if (*bodySize > _maxBodySize)
            {
                break;
            }
            const auto frameEnd = frameStart + PacketHeader::HeaderSize() + *bodySize;
            if (frameEnd > required)
            {
                newSize = std::max(newSize, std::min(frameEnd + kMaxChunkBytes, maxCapacity));
                break;
            }
            frameStart = frameEnd;
        }

        std::vector<byte> grownBytes(newSize);
        if (filled > 0)
        {
            std::memcpy(grownBytes.data(), _bytes.data() + _readPos, filled);
        }
        _bytes = std::move(grownBytes);
        _readPos = 0;
        _writePos = filled;
    }

    bool PacketBuffer::TryExtract(PacketHeader& outHeader, std::vector<byte>& outPayloadBytes)
    {
        const auto available = _writePos - _readPos;
        if (available < PacketHeader::HeaderSize())
        {
            return false;
        }

        PacketHeader header{};
        std::memcpy(&header, _bytes.data() + _readPos, PacketHeader::HeaderSize());

        if (header.bodySize > _maxBodySize)
        {
            throw CoreException(ECoreErrorCode::PacketTooLarge,
                                         "PacketBuffer: 본문 크기가 받기 상한(maxReceiveBody)을 넘어 연결을 종료한다");
        }

        const auto totalSize = PacketHeader::HeaderSize() + header.bodySize;
        if (available < totalSize)
        {
            return false;
        }

        outHeader = header;
        outPayloadBytes.assign(_bytes.begin() + static_cast<std::ptrdiff_t>(_readPos + PacketHeader::HeaderSize()),
                           _bytes.begin() + static_cast<std::ptrdiff_t>(_readPos + totalSize));

        _readPos += totalSize;
        Compact();
        return true;
    }

    void PacketBuffer::Compact()
    {
        if (_readPos == _writePos)
        {
            _readPos = 0;
            _writePos = 0;
            // 큰 프레임으로 자란 버퍼는 다 비면 놓는다(빈 vector 를 이동 대입해야 용량이 풀린다). 작은 프레임만 오가면 기준 아래라
            // 수신마다 놓고 다시 잡지 않는다. 1MB 링크에서 이 되풀이가 얼마나 잦은지는 측정 전이다.
            if (_bytes.capacity() > kShrinkAbove)
            {
                _bytes = std::vector<byte>{};
            }
            return;
        }

        // 읽은 앞부분이 절반을 넘을 때만 당긴다(한 수신에 여러 패킷이 몰려 와 꺼낼 때마다 memmove 하지 않게).
        if (_readPos > _bytes.size() / 2)
        {
            const auto remaining = _writePos - _readPos;
            std::memmove(_bytes.data(), _bytes.data() + _readPos, remaining);
            _readPos = 0;
            _writePos = remaining;
        }
    }
}
