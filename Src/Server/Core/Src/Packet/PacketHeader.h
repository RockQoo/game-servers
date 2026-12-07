#pragma once

namespace Core
{
    // 모든 패킷 앞에 붙는 고정 크기 헤더: [bodySize:4바이트][id:2바이트][본문...] (리틀 엔디안, 빈틈 없음)
    // 캡슐화된 클래스가 아니라 순수 데이터(POD) 구조체라서 멤버 변수 네이밍 컨벤션(trailing
    // underscore)을 적용하지 않고 일반 필드 이름을 그대로 사용한다.
    //
    // **본문 크기 상한은 헤더에 없다.** 길이 필드(uint32)는 4GB 까지 담지만 실제로 받고 보낼 수 있는 크기는
    // 연결마다 다르다(PacketLimits) -- 어떤 연결에 얼마를 줄지는 그 연결을 여는 쪽(서버 앱 설정)이 정한다.
#pragma pack(push, 1)
    struct PacketHeader
    {
        uint32_t bodySize{};  // 헤더를 제외한 본문(payload) 크기(바이트)
        uint16_t id{};        // 애플리케이션이 정의하는 패킷 타입 id

        [[nodiscard]] static constexpr size_t HeaderSize() noexcept
        {
            return sizeof(uint32_t) + sizeof(uint16_t);
        }
    };
#pragma pack(pop)

    static_assert(sizeof(PacketHeader) == 6, "PacketHeader는 6바이트로 빈틈없이 패킹되어야 한다");

    // 연결 하나의 본문 크기 상한(방향별). Core 는 상대가 누구인지(클라이언트·서버) 모르고 숫자만 받는다 --
    // Listener/Connector 를 등록할 때(Service::AddListener/AddConnector) 정하면 그 포트·링크의 모든 세션이 같은 값을 쓴다.
    //   maxReceiveBody  받는 본문 상한. 헤더가 이보다 큰 길이를 말하면 본문을 기다리지 않고 바로 끊는다
    //                   (PacketBuffer 가 예외 -> Session 이 닫음). 조작되었거나 잘못된 길이로부터 버퍼를 지킨다.
    //   maxSendBody     보내는 본문 상한. 넘는 패킷은 소켓에 쓰기 전에 버리고 로그를 남긴다(BuildFrame, Session::SendFrames).
    //                   상대의 maxReceiveBody 보다 크게 잡으면 상대가 끊으므로, 짝이 되는 두 값은 같게 둔다.
    struct PacketLimits
    {
        uint32_t maxReceiveBody{};
        uint32_t maxSendBody{};
    };
}
