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

        if (header.bodySize > PacketHeader::MaxBodySize())
        {
            throw CoreException(ECoreErrorCode::PacketTooLarge,
                                         "PacketBuffer: 본문 크기가 MaxBodySize를 초과하여 연결을 종료한다");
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
