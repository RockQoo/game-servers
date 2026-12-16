#pragma once

#include "Server/Core/Src/Base/RUID.h"
#include "Server/Core/Src/Network/SessionId.h"
#include "Server/Core/Src/Network/Session.h"
#include "Server/Core/Src/Packet/PacketDispatcher.h"
#include "Server/Core/Src/Pipeline/MessageProcessor.h"
#include "Processor/WorldMsg.h"
#include "App/WorldConfig.h"
#include "Server/Common/Gen/Error.h"
#include "Server/Common/Src/PacketId.h"
#include "Server/Common/Gen/ClientWorld.h"
#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Core/Src/Db/DbCommand.h"
#include "Processor/DbProcessor.h"
#include "Bot/BotRegistry.h"
#include "World/KeepAlive.h"
#include "World/PlayerManager.h"

// 자기 포트가 없다: BasicProcessor 가 릴레이 봉투를 열어 같은 레인에서 넘긴다. 흐름(주인):
//   BASIC(clientSessionId) 입력 검사 -> DB(clientSessionId) 조회·비밀번호 확인, 없으면 생성(직업 없으면 LoginClassRequired)
//   -> DB(playerId) 콘텐츠 적재 + CompleteAuth -> BASIC(playerId) BasicProcessor 가 존에 입장(등록부 주인 몫)
// 단계 순서는 레인이 아니라 콜백 사슬이 지키고, 같은 연결의 두 로그인은 isLoginInProgress 가 막는다.
// DB 왕복은 반드시 DB 레인이다: BASIC 에서 쿼리하면 그 레인의 모든 플레이어 패킷이 멈춘다.

// 세션 하나로 부족해 봉투 안의 clientSessionId 를 묶어 넘긴다.
struct LoginContext
{
    Core::Session::SPtr gatewaySession;
    Core::SessionId clientSessionId;
};

class LoginProcessor final : public Core::MessageProcessorBase
{
public:
    // keepAlive: 로그인 결말에서 마지막 수신 시각을 다시 센다(DB 가 느려도 결말 직후 끊지 않게).
    // botRegistry: 오프라인 봇 토큰 대조와 개발 봇 표시(Docs/offline-mode.html).
    LoginProcessor(PlayerManager::RwLocked& playerManager, const KeepAlivePolicy& keepAlive, BotRegistry& botRegistry,
                   const LoginLimits& limits = {});

    [[nodiscard]] std::string_view Name() const override { return "Login"; }
    void RegistHandler() override;

    // 전제: 그 사람의 BASIC 레인에서 부른다.
    void HandleClientPacket(const Core::Session::SPtr& gatewaySession,
                            const Core::SessionId clientSessionId, const PacketId packetId,
                            const std::span<const byte> payloadBytes);

private:
    void Register();

    void HandleLogin(const LoginContext& context, const Common::C2WLogin& packet);

    // 비밀번호 대신 일회용 토큰. 토큰이 맞으면 일반 로그인과 같은 적재·입장 길을 탄다(지우는 것은 인증 확정 직전).
    void HandleOfflineLogin(const LoginContext& context, const Common::C2WOfflineLogin& packet);
    void HandleDevBotProof(const LoginContext& context, const Common::C2WDevBotProof& packet);

    // On* 는 DB 레인 콜백이다. ownerId 앞은 요청 때 묶어 보낸 값이다: 비밀번호는 어디에도 저장하지 않고,
    // 이름을 PlayerInfo 에서 다시 읽으면 같은 연결의 다음 요청이 덮어쓴 값을 볼 수 있다.
    void SelectPlayer(const Core::SessionId clientSessionId, const std::string& playerName,
                      const std::string& password, const Common::ECharacterClass characterClass);
    void OnPlayerSelected(const std::string& playerName, const std::string& password,
                          const Common::ECharacterClass characterClass,
                          const uint64_t ownerId, const bool isSuccess, const Core::DbResult& resultSets);

    // 동시 생성에서 진 쪽은 비밀번호 확인부터 다시 하도록 이름과 비밀번호를 끝까지 나른다.
    void CreatePlayer(const Core::SessionId clientSessionId, const std::string& playerName,
                      const std::string& password, const Common::ECharacterClass characterClass);
    void OnPlayerCreated(const Core::RUID requestedPlayerId, const std::string& playerName,
                         const std::string& password, const Common::ECharacterClass characterClass,
                         const uint64_t ownerId, const bool isSuccess, const Core::DbResult& resultSets);

    // 이 단계만 playerId 의 DB 레인에서 돈다(앞선 접속의 쓰기 뒤에 읽으려고). 그래서 묶어 보낸 clientSessionId 를 쓴다.
    // offlineToken 이 있으면 오프라인 봇 로그인이다(인증 확정 직전에 토큰을 쓴다).
    void LoadPlayerContent(const Core::SessionId clientSessionId, const Core::RUID playerId,
                           const std::optional<Common::BotToken>& offlineToken = std::nullopt);
    void OnPlayerLoaded(const Core::SessionId clientSessionId, const Core::RUID playerId,
                        const std::optional<Common::BotToken>& offlineToken,
                        const uint64_t ownerId, const bool isSuccess, const Core::DbResult& resultSets);

    // 같은 계정의 다른 접속이 남아 있으면 끊기를 지시하고(한 번만) 이 로그인은 LoginPreviousSessionClosing 으로 거절한다. 적재 전과 인증 확정 직전에 본다.
    [[nodiscard]] bool TryRefusePreviousConnection(const Core::SessionId clientSessionId, const Core::RUID playerId);
    [[nodiscard]] bool TryRefuseOfflineLoginWithoutTicket(Core::SessionId clientSessionId, Core::RUID playerId,
                                                          const std::optional<Common::BotToken>& offlineToken);

    void PostFailure(const Core::SessionId clientSessionId, const EErrorCode errorCode);
    void PostSuccess(const Core::RUID playerId);

    void OnLoginFailure(const Core::OwnerId& owner, const LoginFailureBody& body);

    const LoginLimits _limits;

    const KeepAlivePolicy& _keepAlive;

    PlayerManager::RwLocked& _playerManager;

    BotRegistry& _botRegistry;

    // 등록 뒤 읽기 전용이라 여러 BASIC 스레드가 동시에 Dispatch 해도 안전하다.
    Core::PacketDispatcher<PacketId, LoginContext> _clientDispatcher;
};
