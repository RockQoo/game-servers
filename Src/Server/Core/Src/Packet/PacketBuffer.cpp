#include "pch.h"
#include "Server/Core/Src/Packet/PacketBuffer.h"

#include "Server/Core/Src/Base/CoreException.h"

namespace Core
{
    void PacketBuffer::Append(const std::span<const byte> data)
    {
        if (_writePos + data.size() > _buffer.size())
        {
            MakeRoom(data);
        }

        std::memcpy(_buffer.data() + _writePos, data.data(), data.size());
        _writePos += data.size();
    }

    std::optional<uint32_t> PacketBuffer::PeekBodySize(const std::span<const byte> incoming) const noexcept
    {
        // 헤더는 이미 쌓인 바이트와 이번에 들어온 바이트에 걸쳐 있을 수 있다.
        const auto filled = _writePos - _readPos;
        if (filled + incoming.size() < PacketHeader::HeaderSize())
        {
            return std::nullopt;
        }

        std::array<byte, sizeof(PacketHeader)> bytes{};
        const auto fromBuffer = std::min(filled, bytes.size());
        if (fromBuffer > 0)
        {
            std::memcpy(bytes.data(), _buffer.data() + _readPos, fromBuffer);
        }
        std::memcpy(bytes.data() + fromBuffer, incoming.data(), bytes.size() - fromBuffer);
        PacketHeader header{};
        std::memcpy(&header, bytes.data(), sizeof(header));
        return header.bodySize;
    }

    void PacketBuffer::MakeRoom(const std::span<const byte> incoming)
    {
        const auto filled = _writePos - _readPos;
        const auto required = filled + incoming.size();

        // 앞으로 당기기만 해서 들어가면 키우지 않는다.
        if (required <= _buffer.size())
        {
            std::memmove(_buffer.data(), _buffer.data() + _readPos, filled);   // 크기가 0 이 아닌 버퍼라 data() 는 null 이 아니다
            _readPos = 0;
            _writePos = filled;
            return;
        }

        // 작은 프레임이 쌓일 때는 두 배씩. 맨 앞 프레임이 이번 조각으로도 다 오지 않을 만큼 크면 그 프레임 크기로 한 번에 키운다
        // (클라이언트 FrameReader 와 같은 모양) -- 4KB 조각마다 두 배씩 키우면 1MB 프레임 하나에 재할당·복사가 9번이다.
        // 이번 조각 크기만큼 더 잡아, 프레임을 끝내는 조각에 다음 프레임 바이트가 붙어 와도 한 번 더 키우지 않게 한다.
        // 상한을 넘는 길이는 여기서 키우지 않는다(TryExtract 가 본문을 기다리기 전에 끊는다).
        auto newSize = std::max(required, _buffer.size() * 2);
        if (const auto bodySize = PeekBodySize(incoming); bodySize && *bodySize <= _maxBodySize)
        {
            const auto frameSize = PacketHeader::HeaderSize() + *bodySize;
            if (frameSize > required)
            {
                newSize = std::max(newSize, frameSize + incoming.size());
            }
        }

        std::vector<byte> grown(newSize);
        if (filled > 0)
        {
            std::memcpy(grown.data(), _buffer.data() + _readPos, filled);
        }
        _buffer = std::move(grown);
        _readPos = 0;
        _writePos = filled;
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
            // 큰 프레임 때문에 자란 버퍼는 다 비었을 때 놓는다(빈 vector 를 이동 대입해야 용량이 풀린다). 작은 프레임만 오가면(두 배씩, 4KB 조각)
            // 이보다 작게 머물러 수신마다 놓고 다시 잡지 않는다. 대략 60KB(프레임 크기 + 조각 4KB 가 64KB 를 넘는 프레임)부터 매번 놓고 다음 큰 프레임에서
            // 다시 한 번 잡는다. 클라이언트 FrameReader 와 같은 모양이고 기준만 다르다(받기 상한 64KB 인 클라이언트 포트에서 상한대로 채운 프레임
            // 하나로 연결마다 약 68KB 를 끝까지 쥐지 않게). 서버끼리 링크(1MB)에서 큰 프레임이 얼마나 자주 이 일을 되풀이하는지는 측정 전이다.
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
