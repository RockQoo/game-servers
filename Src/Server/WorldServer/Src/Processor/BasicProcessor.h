#pragma once

#include "Server/Core/Src/Base/BasicTypes.h"
#include "Server/Core/Src/Network/Session.h"
#include "Server/Core/Src/Packet/PacketDispatcher.h"
#include "Server/Core/Src/Pipeline/MessageProcessor.h"
#include "Server/Common/Src/PacketId.h"
#include "Server/Common/Src/Packet/LoginPackets.h"
#include "Server/Common/Src/Packet/RelayEnvelope.h"
#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Common/Src/Packet/WorldPackets.h"
#include "Server/Common/Src/Packet/ZoneLinkPackets.h"
#include "Processor/DbProcessor.h"
#include "Processor/WorldMsg.h"
#include "World/KeepAlive.h"
#include "World/PlayerManager.h"
#include "World/ZoneRegistry.h"

// PlayerManager::RwLocked 를 쓰므로 전방 선언으로는 부족하다.
class LoginProcessor;

// BASIC 레인의 본체. 게이트웨이 수신구와 플레이어 콘텐츠 전부가 여기 있다.
//
// **수신이 두 단계로 나뉜다 -- 이게 이 클래스의 형태를 정한다.**
//
//   ① 프로액터(소켓 스레드)  IOCP 완료 + 프레임 조립까지. 껍질은 안 깐다.
//        │ PushMsg(OnRecvStream, Ids().main, OwnerId(링크 세션 id))
//        ▼
//   ② OnRecvStream           **owner = 링크 세션 id.** 릴레이 봉투를 열어 안의
//        │                    clientSessionId를 꺼내 그 사람의 주인을 정한다.
//        │ PushMsg(FromClientStream, GetProcessorId(), OwnerOf(clientSessionId))
//        ▼                    ↑ **자기 자신에게 다시 넣는다** -- 프로세서를 바꾸는 게 아니라
//   ③ OnRecvFromClientStream   스레드를 바꾸는 것이 목적이다.
//                             **owner = playerId(로그인 전이면 clientSessionId).** 여기서
//                             비로소 접속자 수만큼 갈라진다.
//
// **②를 건너뛰고 소켓 스레드에서 주인을 뽑으면 안 된다.** 홉이 하나 줄어 이득처럼 보이지만,
// 주인을 알려면 PlayerManager 를 읽어야 하고 그러면 **소켓 수신 전체가 그 표의 락 하나를
// 통과**한다. 실제로 그렇게 바꿔서 재보니 처리량이 2.7배 나빠지고 스톨 세션이 생겼다.
// ②는 8개 레인에 흩어져 있어서 같은 락을 잡아도 수신을 막지 않는다.
//
// **여기 있는 핸들러는 전부 BASIC 레인에서 불린다.** PlayerManager 는 표를 찾을 때만
// 잠기고, 꺼내 온 PlayerInfo 의 내용은 어피니티가 보호한다(그쪽 클래스 주석).
class BasicProcessor final : public Core::MessageProcessor
{
public:
    // keepAlive: 무패킷 시간 초과 판정(시계·timeout). App 이 소유하고 TimerProcessor 와 같이 빌려 쓴다.
    BasicProcessor(PlayerManager::RwLocked& playerManager, ZoneRegistry::RwLocked& zoneRegistry,
                   LoginProcessor& loginProcessor, const int32_t channelCapacity, const KeepAlivePolicy& keepAlive);

    [[nodiscard]] std::string_view Name() const override { return "Basic"; }
    void RegistHandler() override;

private:
    // ── 레인 사이 메시지 ──────────────────────────────────────────────────────
    // 게이트웨이 링크: ② 주인 뽑기 -> ③ 콘텐츠
    void OnRecvStream(const Core::OwnerId& owner, const std::shared_ptr<const RecvStreamBody>& body);
    void OnRecvFromClientStream(const Core::OwnerId& owner, const RecvStreamBody& body);

    // 존 링크: 같은 2단이다.
    void OnRecvZoneStream(const Core::OwnerId& owner, const std::shared_ptr<const RecvStreamBody>& body);
    void OnFromZoneStream(const Core::OwnerId& owner, const RecvStreamBody& body);

    // 존 링크 종료. body가 없다 -- 주인이 곧 끊긴 세션이다.
    void OnZoneLinkClosed(const Core::OwnerId& owner);

    // Gateway 링크 종료. 그 Gateway 에 붙어 있던 접속자마다 접속 종료를 만들어 각자의 레인에 넣는다.
    void OnGatewayLinkClosed(const Core::OwnerId& owner);

    // 로그인 성공. **owner = playerId**라 그 사람의 게임 패킷과 같은 레인이다 -- 적재와
    // 인증은 LoginProcessor가 DB 레인에서 이미 끝냈고, 여기 남는 일은 존 배정뿐이다.
    void OnLoginSuccess(const Core::OwnerId& owner, const LoginSuccessBody& body);

    // 무패킷 시간 초과 후보의 첫 단계. **owner = Gateway 세션 id** -- 클라이언트 패킷의 첫 단계(OnRecvStream)와 같은 레인이라, 이미 그 레인에
    // 줄 선 그 사람의 패킷 뒤에서 본문의 owner(그 사람 레인)로 넘긴다(2차 리뷰 C1-02). 판정은 하지 않는다.
    void OnKeepAliveCandidate(const Core::OwnerId& owner, const KeepAliveExpiredBody& body);

    // 무패킷 시간 초과 후보(TIMER 레인이 고름). **owner = 그 사람의 주인**(로그인 전 clientSessionId / 뒤 playerId)이라 그 사람의 패킷과
    // 같은 레인에서 판정을 다시 하고, 고를 때의 그 접속(clientSessionId 로 찾는다)이 여전히 시간 초과면(로그인 전이면 로그인 DB 왕복 중도
    // 아니면) Gateway 에 W2GDisconnectClient 를 한 번 보낸다. 정리는 Gateway 가 닫은 뒤 평소 끊김 길이 한다.
    void OnKeepAliveExpired(const Core::OwnerId& owner, const KeepAliveExpiredBody& body);

    // 입장할 존을 정해 콘텐츠를 실어 보낸다. 캐시는 이미 채워져 있다.
    void CompleteLogin(const Common::PlayerId playerId);

    void RegisterPackets();

    // 로그인 전이면 세션 id, 뒤면 playerId (불변 규칙 3).
    [[nodiscard]] Core::OwnerId OwnerOf(const Core::SessionId clientSessionId) const;

    // 봉투에서 꺼낸 값. 봉투 안의 패킷 핸들러가 문맥으로 받는다 -- 패킷 구조체에는 세션 id 가 없다.
    struct GatewayStreamContext
    {
        Core::Session::SPtr gatewaySession;
        Core::SessionId clientSessionId{};
    };

    struct ZoneStreamContext
    {
        Core::Session::SPtr zoneSession;
        Common::PlayerId playerId;
        Core::SessionId clientSessionId{};
    };

    // Gateway 링크에서 온 패킷 / Zone 링크에서 온 패킷. 표를 둘로 나눠 둔 이유는 **어느
    // 링크로 들어올 수 있는 패킷인지가 표에 드러나게** 하려는 것이다(id는 겹치지 않아서
    // 하나로 합쳐도 돌기는 한다).
    void DispatchFromGateway(const PacketId packetId, const Core::Session::SPtr& gatewaySession,
                             const std::span<const byte> payload);
    void DispatchFromZone(const PacketId packetId, const Core::Session::SPtr& zoneSession,
                          const std::span<const byte> payload);

    // Zone 링크가 끊겼다. 한 Zone 프로세스가 존 여러 개를 호스팅하므로 그 세션으로 등록된
    // zoneId를 **전부** 지워야 끊긴 세션으로 계속 라우팅되는 걸 막는다.
    void RemoveZoneLink(const Core::SessionId zoneSessionId);

    // 아래 핸들러는 전부 **해석이 끝난 패킷 구조체**를 받는다 -- 역직렬화와 형식 검증은
    // 디스패치 앞(Core::PacketDispatcher)에서 끝난다.

    // --- Gateway 링크 ---
    // G2WRelay 봉투를 연다. 안쪽이 접속 알림(G2W)이면 아래 둘로, 클라이언트 패킷이면 로그인 또는 존으로 보낸다.
    void HandleFromClient(const Core::Session::SPtr& gatewaySession, const Common::G2WRelay& packet);
    void HandleClientConnected(const GatewayStreamContext& context, const Common::G2WClientConnected& packet);
    void HandleClientDisconnected(const GatewayStreamContext& context, const Common::G2WClientDisconnected& packet);

    // --- Zone 링크 ---
    void HandleZoneRegister(const Core::Session::SPtr& zoneSession, const Common::Z2WZoneRegister& registerPacket);
    void HandleForwardToWorld(const Core::Session::SPtr& zoneSession, const Common::Z2WRelay& packet);

    // 고스트 조각(경로 A). 보낸 존의 옆 존마다 그 존 근처 것만 골라 넘긴다. 링크 레인에서 바로 처리한다(보낸 존 순서 유지).
    void HandleGhostSync(const Core::Session::SPtr& zoneSession, const Common::Z2WGhostSync& sync);

    // Z2WPlayerStream 봉투를 연다. 안쪽이 Z2W 면 아래 핸들러로, 클라이언트 원본(C2Z)이면 되돌아온 요청이다.
    void HandleFromZonePlayer(const Core::Session::SPtr& zoneSession, const Common::Z2WPlayerStream& packet);
    void HandleZoneTransfer(const ZoneStreamContext& context, const Common::Z2WZoneTransfer& transfer);

    // 두 단계 퇴장의 끝. 퇴장 중인 사람의 현재 존이 보낸 응답이면 캐시를 지운다.
    void HandleLeaveZoneDone(const ZoneStreamContext& context, const Common::Z2WLeaveZoneDone& packet);

    // 존 이동이 시작돼 존이 처리하지 못하고 돌려보낸 요청을 그 사람이 지금 있는 존으로 다시 넣는다.
    void BounceToCurrentZone(const ZoneStreamContext& context, const PacketId innerPacketId,
                             const std::span<const byte> innerPayload);

    // 존이 올린 태스크 목록을 World 캐시에 반영하고, 같은 내용을 DB에 쓴다.
    // DB 작업은 SP 목록으로 모아 playerId를 주인으로 DB 레인에 한 번에 넘긴다(DbProcessor::Execute)
    // -- UnitOfWork 하나가 트랜잭션 하나다.
    void HandleUnitOfWorkStream(const ZoneStreamContext& context, const Common::Z2WUnitOfWorkStream& packet);

    // W2ZEnterZone 을 캐시의 콘텐츠와 함께 만들어 그 사람의 봉투에 실어 존에 보낸다. 신규 입장·핸드오프·되돌림이
    // 모두 여기를 지나고, 본문이 프레임 상한을 넘지 않게 우편을 잘라 싣는 것도 여기서 한다.
    void SendEnterZone(const Core::Session::SPtr& zoneSession, const PlayerInfo& player,
                       const Common::W2ZEnterZoneHead& enterZone) const;


    // 이동 대상 존을 못 찾았을 때 플레이어를 원래 존으로 되돌린다. 보낸 존은 그 사람을 존
    // 이동 잠금을 건 채 들고 있어서, 되돌리지 않으면 잠금이 풀리지 않아 경계에 갇힌다.
    // transfer를 값으로 받는 이유: 좌표를 원래 존 안쪽으로 보정해서 그대로 다시 보낸다.
    void ReturnToSourceZone(PlayerInfo& player, Common::Z2WZoneTransfer transfer);

    // 그 사람의 배정을 바꾸고 존·채널 인원 수를 같이 고친다. **배정을 바꾸는 자리는 전부 이걸 거친다** --
    // 한 곳이라도 SetZoneKey 를 직접 부르면 인원 수가 실제와 갈라져 채널 고르기가 틀어진다.
    void MoveToZone(PlayerInfo& player, const ZoneKey to) const;

    // 캐시에서 지우기 직전에 부른다. 있던 존·채널의 인원을 하나 뺀다.
    void ReleaseZone(PlayerInfo& player) const;

    // 존에서 온 메시지가 그 사람이 지금 있는 존·채널의 연결에서 왔는가. **채널이 다르면 zoneId 가 같다** --
    // zoneId 만 비교하면 다른 채널의 같은 존이 보낸 늦은 메시지를 받아 버린다.
    [[nodiscard]] bool IsFromCurrentZone(const PlayerInfo& player, const Core::Session::SPtr& zoneSession) const;

    // 둘 다 App 이 소유하고 여기는 빌려 쓴다. 표를 여러 처리기와 I/O 핸들러가 같이 보므로
    // 어느 한 처리기의 것이라고 하기 어렵다(shared_ptr 로 바꿔도 그 사실은 같고, App 이
    // 레인보다 늦게 죽는 것이 이미 보장돼 있어 참조로 충분하다).
    // **Gateway 링크마다 접속 중인 clientSessionId.** 그 링크의 수신 레인(OnRecvStream)이 접속·종료
    // 패킷을 넘길 때 같이 고친다. 링크가 끊기면 이 목록으로 접속 종료를 만든다 -- PlayerManager 를
    // 보면 아직 각자의 레인에서 등록이 안 된 접속을 놓친다. 링크마다 레인이 달라 잠금이 있다.
    std::mutex _gatewayClientsMutex;
    std::unordered_map<Core::SessionId, std::unordered_set<Core::SessionId>> _gatewayClients;

    PlayerManager::RwLocked& _playerManager;
    ZoneRegistry::RwLocked& _zoneRegistry;
    const int32_t _channelCapacity;
    const KeepAlivePolicy& _keepAlive;

    LoginProcessor& _loginProcessor;

    Core::PacketDispatcher<PacketId, Core::Session::SPtr> _gatewayDispatcher;
    Core::PacketDispatcher<PacketId, Core::Session::SPtr> _zoneDispatcher;

    // 봉투 안쪽. 접속 알림(G2W 대역)과 존이 보낸 사람 단위 패킷(Z2W 대역).
    Core::PacketDispatcher<PacketId, GatewayStreamContext> _gatewayStreamDispatcher;
    Core::PacketDispatcher<PacketId, ZoneStreamContext> _zoneStreamDispatcher;
};
