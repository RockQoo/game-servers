#pragma once

#include "Server/Core/Src/Base/BasicTypes.h"
#include "Server/Core/Src/Network/Session.h"
#include "Server/Core/Src/Packet/PacketDispatcher.h"
#include "Server/Core/Src/Pipeline/MessageProcessor.h"
#include "Server/Common/Src/PacketId.h"
#include "Server/Common/Gen/ClientWorld.h"
#include "Server/Common/Gen/GatewayWorld.h"
#include "Server/Common/Src/Packet/RelayEnvelope.h"
#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Common/Src/Packet/ZoneLinkPackets.h"
#include "Processor/DbProcessor.h"
#include "Processor/WorldMsg.h"
#include "Bot/BotRegistry.h"
#include "Bot/ClassSkills.h"
#include "World/KeepAlive.h"
#include "World/PlayerManager.h"
#include "World/ZoneRegistry.h"

class LoginProcessor;

// 수신이 두 단계다: ② OnRecvStream(owner = 링크 세션 id)이 앞 세션ID 로 주인을 정하고 ③ OnRecvFromClientStream
// (owner = 로그인 전 clientSessionId / 뒤 playerId)으로 자기 자신에게 다시 넣는다(스레드를 바꾸려고).
// 소켓 스레드에서 주인을 뽑지 않는 이유는 WorldMsg.h OnRecvStream(측정으로 정했다).
// 핸들러는 전부 BASIC 레인에서 불리고, 꺼낸 PlayerInfo 내용은 레인 어피니티가 지킨다.
class BasicProcessor final : public Core::MessageProcessorBase
{
public:
    BasicProcessor(PlayerManager::RwLocked& playerManager, ZoneRegistry::RwLocked& zoneRegistry,
                   LoginProcessor& loginProcessor, const int32_t channelCapacity, const KeepAlivePolicy& keepAlive,
                   BotRegistry& botRegistry, const ClassSkills& classSkills);

    [[nodiscard]] std::string_view Name() const override { return "Basic"; }
    void RegistHandler() override;

private:
    // ── 레인 사이 메시지 ──────────────────────────────────────────────────────
    void OnRecvStream(const Core::OwnerId& owner, const std::shared_ptr<const RecvStreamBody>& body);
    void OnRecvFromClientStream(const Core::OwnerId& owner, const RecvStreamBody& body);

    void OnRecvZoneStream(const Core::OwnerId& owner, const std::shared_ptr<const RecvStreamBody>& body);
    void OnFromZoneStream(const Core::OwnerId& owner, const RecvStreamBody& body);

    void OnZoneLinkClosed(const Core::OwnerId& owner);

    void OnGatewayLinkClosed(const Core::OwnerId& owner);

    // ── BotServer 링크(owner = 링크 세션 id) ──
    void OnBotLinkOpened(const Core::OwnerId& owner, const RecvStreamBody& body);
    void OnRecvBotStream(const Core::OwnerId& owner, const RecvStreamBody& body);
    void OnBotLinkClosed(const Core::OwnerId& owner);

    // 그 사람 레인(playerId)에서. 검사를 통과하면 토큰을 만들어 BotServer 에 넘기고 결과를 돌려준다(자세히: Docs/offline-mode.html).
    void HandleOfflineStart(const Core::Session::SPtr& gatewaySession, const Core::SessionId clientSessionId,
                            const std::span<const byte> data);
    [[nodiscard]] Common::EErrorCode CheckOfflineStart(const PlayerInfo* client,
                                                       const Common::C2WOfflineStart& packet) const;

    // owner = playerId(그 사람의 게임 패킷과 같은 레인). 적재와 인증은 이미 끝났다.
    void OnLoginSuccess(const Core::OwnerId& owner, const LoginSuccessBody& body);

    // owner = Gateway 세션 id: 클라이언트 패킷의 첫 단계와 같은 레인이라 이미 줄 선 그 사람의 패킷 뒤에서 넘긴다. 판정하지 않는다.
    void OnKeepAliveCandidate(const Core::OwnerId& owner, const KeepAliveExpiredBody& body);

    // owner = 그 사람의 주인. 고를 때의 접속으로 찾아 판정을 다시 하고 끊기를 한 번 지시한다(정리는 평소 끊김 길).
    void OnKeepAliveExpired(const Core::OwnerId& owner, const KeepAliveExpiredBody& body);

    void CompleteLogin(const Common::PlayerId playerId);

    void RegisterPackets();

    // 로그인 전이면 세션 id, 뒤면 playerId(불변 규칙 3).
    [[nodiscard]] Core::OwnerId OwnerOf(const Core::SessionId clientSessionId) const;

    // 패킷 구조체에는 세션 id 가 없어 봉투에서 꺼낸 값을 문맥으로 넘긴다.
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

    void DispatchFromZone(const PacketId packetId, const Core::Session::SPtr& zoneSession,
                          const std::span<const byte> payloadBytes);

    void RemoveZoneLink(const Core::SessionId zoneSessionId);

    // --- Gateway 링크 ---
    // Gateway 링크의 모든 패킷은 [패킷ID 그대로][세션ID 8바이트][패킷 데이터]라 표 대신 여기서 대역으로 가른다.
    void HandleFromClient(const Core::Session::SPtr& gatewaySession, const PacketId packetId,
                          const Core::SessionId clientSessionId, const std::span<const byte> data);
    void HandleClientConnected(const GatewayStreamContext& context, const Common::G2WClientConnected& packet);
    void HandleClientDisconnected(const GatewayStreamContext& context, const Common::G2WClientDisconnected& packet);

    // --- Zone 링크 ---
    void HandleZoneRegister(const Core::Session::SPtr& zoneSession, const Common::Z2WZoneRegister& registerPacket);
    void HandleForwardToWorld(const Core::Session::SPtr& zoneSession, const Common::Z2WRelay& packet);
    void ForwardClientBundle(std::span<const byte> payloadBytes);
    void DropClientBundle(uint64_t gatewayLinkId, std::span<const byte> records);

    // 링크 레인에서 바로 처리한다(보낸 존의 순서 유지).
    void HandleGhostSync(const Core::Session::SPtr& zoneSession, const Common::Z2WGhostSync& sync);

    // 안쪽이 클라이언트 원본(C2Z)이면 존 이동 때문에 되돌아온 요청이다.
    void HandleFromZonePlayer(const Core::Session::SPtr& zoneSession, const Common::Z2WPlayerStream& packet);
    void HandleZoneTransfer(const ZoneStreamContext& context, const Common::Z2WZoneTransfer& transfer);

    // 두 단계 퇴장의 끝. 현재 존이 보낸 응답일 때만 캐시를 지운다.
    void HandleLeaveZoneDone(const ZoneStreamContext& context, const Common::Z2WLeaveZoneDone& packet);

    void BounceToCurrentZone(const ZoneStreamContext& context, const PacketId innerPacketId,
                             const std::span<const byte> innerPayloadBytes);

    // UnitOfWork 하나 = 트랜잭션 하나(playerId 주인 DB 레인).
    void HandleUnitOfWorkStream(const ZoneStreamContext& context, const Common::Z2WUnitOfWorkStream& packet);

    // 신규 입장·핸드오프·되돌림이 모두 여기를 지난다(우편 자르기 FitMailsInFrame 도 여기서).
    void SendEnterZone(const Core::Session::SPtr& zoneSession, const PlayerInfo& player,
                       const Common::W2ZEnterZoneHead& enterZone) const;

    // 되돌리지 않으면 보낸 존의 존 이동 잠금이 안 풀려 경계에 갇힌다. transfer 는 좌표를 보정해 다시 보내려고 값으로 받는다.
    void ReturnToSourceZone(PlayerInfo& player, Common::Z2WZoneTransfer transfer);

    // 배정을 바꾸는 자리는 전부 이것을 거친다: SetZoneKey 를 직접 부르면 인원 수가 갈라져 채널 고르기가 틀어진다.
    void MoveToZone(PlayerInfo& player, const ZoneKey to) const;

    // 전제: 캐시에서 지우기 직전에 부른다.
    void ReleaseZone(PlayerInfo& player) const;

    // 연결로 비교한다: zoneId 만 비교하면 다른 채널의 같은 존이 보낸 늦은 메시지를 받아 버린다.
    [[nodiscard]] bool IsFromCurrentZone(const PlayerInfo& player, const Core::Session::SPtr& zoneSession) const;

    // Gateway 링크마다 접속 중인 clientSessionId(링크 수신 레인이 고친다). 링크가 끊기면 이것으로 접속 종료를 만든다:
    // PlayerManager 를 보면 아직 각자의 레인에서 등록되지 않은 접속을 놓친다. 링크마다 레인이 달라 잠금이 있다.
    std::mutex _gatewayClientsMutex;
    std::unordered_map<Core::SessionId, std::unordered_set<Core::SessionId>> _gatewayClients;

    // 존이 보낸 묶음의 gatewayLinkId -> 링크. 쓰기는 Gateway 링크 레인, 읽기는 존 링크 레인들.
    std::mutex _gatewayLinksMutex;
    std::unordered_map<Core::SessionId, Core::Session::SPtr> _gatewayLinks;

    // 버린 묶음 로그는 초당 한 줄: 끊긴 Gateway 몫은 틱마다 존 수만큼 온다. 여러 존 링크 레인이 같이 쓴다.
    std::atomic<uint64_t> _droppedBundlesSinceLog{0};
    std::atomic<int64_t> _nextDropLogNs{0};

    PlayerManager::RwLocked& _playerManager;
    ZoneRegistry::RwLocked& _zoneRegistry;
    const int32_t _channelCapacity;
    const KeepAlivePolicy& _keepAlive;

    LoginProcessor& _loginProcessor;
    BotRegistry& _botRegistry;
    const ClassSkills& _classSkills;

    Core::PacketDispatcher<PacketId, Core::Session::SPtr> _zoneDispatcher;

    Core::PacketDispatcher<PacketId, GatewayStreamContext> _gatewayStreamDispatcher;
    Core::PacketDispatcher<PacketId, ZoneStreamContext> _zoneStreamDispatcher;
};
