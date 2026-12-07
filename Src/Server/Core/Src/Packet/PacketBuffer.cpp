#include "pch.h"
#include "Server/Core/Src/Packet/PacketBuffer.h"

#include "Server/Core/Src/Base/CoreException.h"

namespace Core
{
    void PacketBuffer::Append(const std::span<const byte> data)
    {
        if (_writePos + data.size() > _buffer.size())
        {
            _buffer.resize(std::max(_writePos + data.size(), _buffer.size() * 2 + data.size()));
        }

        std::memcpy(_buffer.data() + _writePos, data.data(), data.size());
        _writePos += data.size();
    }

    bool PacketBuffer::TryExtract(PacketHeader& outHeader, std::vector<byte>& outPayload)
    {
        const auto available = _writePos - _readPos;
        if (available < PacketHeader::HeaderSize())
        {
            return false;
        }

        PacketHeader header{};
        std::memcpy(&header, _buffer.data() + _readPos, PacketHeader::HeaderSize());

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
        outPayload.assign(_buffer.begin() + static_cast<std::ptrdiff_t>(_readPos + PacketHeader::HeaderSize()),
                           _buffer.begin() + static_cast<std::ptrdiff_t>(_readPos + totalSize));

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
            // 큰 프레임 때문에 자란 버퍼는 다 비었을 때 놓는다(빈 vector 를 이동 대입해야 용량이 풀린다). 평소 수신(4KB 씩)으로 자라는 크기는
            // 이보다 작아 수신마다 놓고 다시 잡지 않는다. 클라이언트 FrameReader 와 같은 모양이고 기준만 다르다(받기 상한 64KB 인 클라이언트 포트에서
            // 상한대로 채운 프레임 하나로 연결마다 약 124KB 를 끝까지 쥐지 않게).
            if (_buffer.capacity() > kShrinkAbove)
            {
                _buffer = std::vector<byte>{};
            }
            return;
        }

        // 이미 읽은 앞부분이 버퍼 절반을 넘을 때만 당겨온다; 패킷 하나 꺼낼 때마다 매번
        // memmove 하는 비용을 피하기 위함이다 (한 번의 TCP 수신에 여러 패킷이 몰려 있는 경우가 많음).
        if (_readPos > _buffer.size() / 2)
        {
            const auto remaining = _writePos - _readPos;
            std::memmove(_buffer.data(), _buffer.data() + _readPos, remaining);
            _readPos = 0;
            _writePos = remaining;
        }
    }
}
