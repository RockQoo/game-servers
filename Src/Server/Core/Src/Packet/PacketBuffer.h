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

        // 한 번에 Append 하는 조각의 최대 크기(Session 이 한 번에 받는 크기, Session::kReceiveBufferSize 가 이 값을 쓴다).
        // 큰 프레임은 '프레임 + 이만큼'으로 한 번에 자란다. 더 큰 조각도 받지만 그때는 한 번 더 자랄 수 있다.
        static constexpr size_t kMaxChunkBytes = 4096;

        void Append(std::span<const byte> data);

        // 완전한 패킷이 있으면 꺼낸다. 헤더가 생성자에서 받은 상한을 넘는 본문 크기를 주장하면 본문을 기다리지 않고
        // CoreException(ECoreErrorCode::PacketTooLarge)을 던진다(손상되었거나 악의적인 스트림으로부터 보호).
        //
        // 메모리: 버퍼는 작은 프레임이 쌓일 때 두 배씩, 큰 프레임은 헤더가 말하는 그 프레임 끝까지(앞에 쌓인 프레임 포함) + 조각 최대(kMaxChunkBytes)로 한 번에 자란다(Append).
        // 어느 쪽도 '헤더 6 + 받기 상한 + kMaxChunkBytes' 를 넘겨 잡지 않는다(전제 둘: 조각이 kMaxChunkBytes 이하이고, 다음 Append 전에 TryExtract 를 false 가 나올 때까지 불러 다 꺼낸다 -- Session::OnRecv 가
        // 닫히지 않은 동안 그렇게 쓰고, 처리기가 Close 해 꺼내기를 멈추면 남은 바이트를 둔 채 그 뒤로는 Append 자체를 하지 않아 전제가 깨지지 않는다. 꺼내지 않고 Append 를 이어 부르면 쌓인 바이트만큼 상한을 넘어 자란다. PacketBufferTest.WorstCaseCapacityIsTheLimitPlusOneChunk).
        // 상한을 넘는 길이로는 키우지 않지만, **상한 안의 길이를 말하는 헤더 6바이트만으로 그 프레임 크기를 잡게 할 수는 있다** -- 그래서
        // 연결 하나가 잡을 수 있는 최악은 그 값이다(클라이언트 포트 64KB 상한: 6 + 65536 + 4096 = 69638바이트, 약 68KB. 서버끼리 1MB: 1052678바이트). 64KB 를 넘게 자란 버퍼는 다 비면 놓으므로
        // 정직한 연결이 큰 프레임 하나를 받은 뒤 그 메모리를 끝까지 쥐지는 않는다. 그러나 **악의적인 연결은 큰 프레임 뒤에 다음 프레임 1바이트만
        // (또는 헤더 + 본문 일부만) 보내고 멈춰 버퍼를 비우지 않으면 연결이 끝날 때까지 최악만큼 쥔다** -- 이것은 여기서 막지 않는다.
        // 그런 연결을 끊는 일은 Core 밖(서버의 KeepAlive)이 한다: 완전한 프레임을 하나도 보내지 않는 연결은 시간 초과(접속 뒤 첫 패킷
        // Gateway 5초, 그 뒤 로그인 전·뒤 World 13초)가 끊지만, 시간 초과 안에 패킷을 계속 보내며 버퍼를 비우지 않는(다음 프레임
        // 1바이트를 남기는) 연결은 여전히 놓지 않는다.
        [[nodiscard]] bool TryExtract(PacketHeader& outHeader, std::vector<byte>& outPayload);

        // 지금 잡고 있는 메모리(바이트, 시험·계측용).
        [[nodiscard]] size_t Capacity() const noexcept { return _buffer.capacity(); }

        // 쌓였지만 아직 꺼내지 않은 바이트(시험용).
        [[nodiscard]] size_t BufferedBytes() const noexcept { return _writePos - _readPos; }

    private:
        void Compact();

        // 들어온 조각을 붙일 자리를 만든다: 앞으로 당겨서 들어가면 당기기만, 아니면 키운다(Append).
        void MakeRoom(std::span<const byte> incoming);

        // (쌓인 바이트 + 들어온 조각)의 offset 위치에서 시작하는 프레임 헤더가 다 있으면 본문 크기를 돌려준다.
        [[nodiscard]] std::optional<uint32_t> PeekBodySize(size_t offset, std::span<const byte> incoming) const noexcept;

        // 다 비었을 때 버퍼가 이보다 크면 놓는다(PacketBuffer.cpp Compact).
        static constexpr size_t kShrinkAbove = 64 * 1024;

        const uint32_t _maxBodySize;
        std::vector<byte> _buffer;
        size_t _readPos{0};
        size_t _writePos{0};
    };
}
