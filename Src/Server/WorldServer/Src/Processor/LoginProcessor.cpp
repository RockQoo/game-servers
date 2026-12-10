#include "pch.h"
#include "Processor/LoginProcessor.h"

#include "Processor/ProcessorIds.h"
#include "Server/Core/Src/Pipeline/ProducerHolder.h"

#include "Db/AutoSpCommands.h"
#include "Server/Core/Src/Db/DbConnection.h"
#include "Db/PasswordHash.h"
#include "Packet/LoginResult.h"
#include "World/PlayerManager.h"

#include "Server/Core/Src/Network/Session.h"
#include "Server/Common/Gen/ClientWorld.h"
#include "Server/Common/Gen/GatewayWorld.h"
#include "Server/Common/Src/Packet/Wire.h"

LoginProcessor::LoginProcessor(PlayerManager::RwLocked& playerManager, const KeepAlivePolicy& keepAlive,
                               BotRegistry& botRegistry, const LoginLimits& limits)
    : _limits(limits)
    , _keepAlive(keepAlive)
    , _playerManager(playerManager)
    , _botRegistry(botRegistry)
{
}

namespace
{
    // NVARCHAR 글자 수(UTF-16). 잘못된 UTF-8 이면 0.
    [[nodiscard]] size_t CountUtf16Units(const std::string& text)
    {
        if (text.empty())
        {
            return 0;
        }
        const int32_t units = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                                                  static_cast<int>(text.size()), nullptr, 0);
        return units > 0 ? static_cast<size_t>(units) : 0;
    }
}

void LoginProcessor::RegistHandler()
{
    Regist(EWorldMsg::LoginFailure, &LoginProcessor::OnLoginFailure);

    Register();
}

void LoginProcessor::Register()
{
    _clientDispatcher.Register(this, &LoginProcessor::HandleLogin);
    _clientDispatcher.Register(this, &LoginProcessor::HandleOfflineLogin);
    _clientDispatcher.Register(this, &LoginProcessor::HandleDevBotProof);
}

void LoginProcessor::HandleClientPacket(const Core::Session::SPtr& gatewaySession,
                                        const Core::SessionId clientSessionId, const PacketId packetId,
                                        const std::span<const byte> payload)
{
    if (!_clientDispatcher.HasHandler(packetId))
    {
        LOG.Warning(ELogCategory::Gateway, "처리하지 않는 C2W 패킷")
            .KV("ClientSessionId", clientSessionId).KV("PacketId", static_cast<uint16_t>(packetId));
        return;
    }

    _clientDispatcher.Dispatch(packetId, LoginContext{gatewaySession, clientSessionId}, payload);
}

void LoginProcessor::HandleLogin(const LoginContext& context, const Common::C2WLogin& packet)
{
    const auto& gatewaySession = context.gatewaySession;
    const auto clientSessionId = context.clientSessionId;

    const auto& playerName = packet.playerName;
    const auto& password = packet.password;

    // 모르는 직업을 그대로 두면 DB CHECK 에 걸려 DB 실패로 보인다.
    const auto characterClass = packet.characterClass;
    if (playerName.empty() || playerName.size() > _limits.maxNameBytes
        || CountUtf16Units(playerName) == 0 || CountUtf16Units(playerName) > _limits.maxNameChars
        || password.empty() || password.size() > _limits.maxPasswordBytes
        || (characterClass != Common::ECharacterClass::None && !Common::IsPlayableClass(characterClass)))
    {
        SendLoginResult(gatewaySession, clientSessionId, EErrorCode::LoginInvalidInput, 0, {});
        return;
    }

    const auto client = _playerManager->Get(clientSessionId);
    if (!client)
    {
        // 접속 알림과 같은 레인이라 먼저 올 수 없다. 찍히면 그 전제가 깨진 것이다.
        LOG.Warning(ELogCategory::Gateway, "등록되지 않은 세션의 로그인 시도")
            .KV("ClientSessionId", clientSessionId);
        return;
    }

    if (client->IsAuthenticated())
    {
        SendLoginResult(gatewaySession, clientSessionId, EErrorCode::LoginAlreadyAuthenticated, 0, {});
        return;
    }

    if (client->loginInProgress)
    {
        SendLoginResult(gatewaySession, clientSessionId, EErrorCode::LoginInProgress, 0, {});
        return;
    }
    client->loginInProgress = true;

    // 표가 아니라 그 사람을 고치는 것이라 쓰기 잠금이 필요 없다(이 세션 레인 전용).
    client->playerName = playerName;

    SelectPlayer(clientSessionId, playerName, password, characterClass);
}

void LoginProcessor::HandleOfflineLogin(const LoginContext& context, const Common::C2WOfflineLogin& packet)
{
    const auto& gatewaySession = context.gatewaySession;
    const auto clientSessionId = context.clientSessionId;

    const auto client = _playerManager->Get(clientSessionId);
    if (!client)
    {
        LOG.Warning(ELogCategory::Gateway, "등록되지 않은 세션의 오프라인 로그인 시도").KV("ClientSessionId", clientSessionId);
        return;
    }
    if (client->IsDisconnectRequested())
    {
        return;
    }
    if (client->IsAuthenticated())
    {
        SendLoginResult(gatewaySession, clientSessionId, EErrorCode::LoginAlreadyAuthenticated, 0, {});
        return;
    }
    if (client->loginInProgress)
    {
        SendLoginResult(gatewaySession, clientSessionId, EErrorCode::LoginInProgress, 0, {});
        return;
    }

    // playerId 는 누구의 토큰과 대조할지 고르는 데만 쓴다: 토큰이 틀리면 그 playerId 로는 아무것도 하지 않는다.
    const Common::PlayerId playerId{packet.playerId};
    const auto playerName = _botRegistry.PeekTicket(playerId, packet.token, _keepAlive.Now());
    if (!playerId.IsValid() || !playerName)
    {
        ++client->offlineTokenFailures;
        LOG.Warning(ELogCategory::Gateway, "오프라인 로그인 토큰이 맞지 않아 거절")
            .KV("ClientSessionId", clientSessionId).KV("PlayerId", packet.playerId).KV("Failures", client->offlineTokenFailures);
        SendLoginResult(gatewaySession, clientSessionId, EErrorCode::LoginOfflineTokenInvalid, 0, {});
        // 토큰은 BotServer 만 알고 128비트라 맞힐 수 없다. 되풀이하는 접속은 레인 일과 로그만 늘리므로 끊는다.
        // 재현: WorldOfflineTest.RepeatedWrongOfflineTokensOnOneConnectionGetItCut
        if (client->offlineTokenFailures > _limits.maxOfflineTokenFailures && gatewaySession && client->TryMarkDisconnectRequested())
        {
            LOG.Warning(ELogCategory::Gateway, "틀린 오프라인 토큰을 상한보다 많이 보내 끊는다")
                .KV("ClientSessionId", clientSessionId).KV("Failures", client->offlineTokenFailures);
            Common::SendPacket(gatewaySession, Common::W2GDisconnectClient{.clientSessionId = static_cast<uint64_t>(clientSessionId)});
        }
        return;
    }

    client->loginInProgress = true;
    client->playerName = *playerName;
    LoadPlayerContent(clientSessionId, playerId.Value(), packet.token);
}

void LoginProcessor::HandleDevBotProof(const LoginContext& context, const Common::C2WDevBotProof& packet)
{
    const auto client = _playerManager->Get(context.clientSessionId);
    // 로그인 앞에서만 받는다: 그 뒤에 바꾸면 이미 정한 봇 종류와 어긋난다.
    if (!client || client->IsAuthenticated() || client->loginInProgress)
    {
        LOG.Warning(ELogCategory::Gateway, "로그인 앞이 아닌 개발 봇 증명, 버림").KV("ClientSessionId", context.clientSessionId);
        return;
    }
    client->devBotProof = packet.token;
}

void LoginProcessor::SelectPlayer(const Core::SessionId clientSessionId, const std::string& playerName,
                                  const std::string& password, const Common::ECharacterClass characterClass)
{
    AutoSpCommands autoSpCommands(clientSessionId, false,
        this, &LoginProcessor::OnPlayerSelected, playerName, password, characterClass);

    autoSpCommands.Add(Core::DbCommand{"dbo.usp_players_select", {playerName}});
}

void LoginProcessor::OnPlayerSelected(const std::string& playerName, const std::string& password,
                                      const Common::ECharacterClass characterClass,
                                      const uint64_t ownerId, const bool succeeded, const Core::DbResult& dbResult)
{
    const auto clientSessionId = static_cast<Core::SessionId>(ownerId);

    if (!succeeded)
    {
        PostFailure(clientSessionId, EErrorCode::LoginDbFailure);
        return;
    }

    // DB를 다녀오는 동안 접속이 끊겼을 수 있다. 그러면 등록이 이미 지워져 있다.
    const auto client = _playerManager->Get(clientSessionId);
    if (!client)
    {
        LOG.Info(ELogCategory::Gateway, "로그인 처리 중 접속이 끊겼다").KV("ClientSessionId", clientSessionId);
        return;
    }

    // 비밀번호는 서버에서 비교한다: SP 에서 하면 평문이 와이어와 DB 로그에 남는다.
    if (const auto* const row = Core::FirstRow(dbResult); row != nullptr)
    {
        const auto playerId = Core::GetInt64(*row, 0);
        const auto storedHash = Core::GetString(*row, 2);
        if (!playerId || !storedHash)
        {
            LOG.Error(ELogCategory::Db, "usp_players_select의 결과 컬럼 형태가 예상과 다르다")
                .KV("PlayerName", playerName);
            PostFailure(clientSessionId, EErrorCode::LoginDbFailure);
            return;
        }

        if (!VerifyPassword(password, *storedHash))
        {
            PostFailure(clientSessionId, EErrorCode::LoginWrongPassword);
            return;
        }

        LoadPlayerContent(clientSessionId, *playerId);
        return;
    }

    // 실패 경로로 닫아야 같은 연결이 직업을 붙여 다시 보낼 수 있다(loginInProgress 를 내린다).
    if (characterClass == Common::ECharacterClass::None)
    {
        PostFailure(clientSessionId, EErrorCode::LoginClassRequired);
        return;
    }

    CreatePlayer(clientSessionId, playerName, password, characterClass);
}

void LoginProcessor::CreatePlayer(const Core::SessionId clientSessionId, const std::string& playerName,
                                  const std::string& password, const Common::ECharacterClass characterClass)
{
    auto storedHash = HashPassword(password);
    if (storedHash.empty())
    {
        // 빈 해시를 넣으면 그 플레이어는 영원히 로그인할 수 없다.
        LOG.Error(ELogCategory::Db, "비밀번호 해시 생성 실패, 플레이어 생성 중단").KV("PlayerName", playerName);
        PostFailure(clientSessionId, EErrorCode::LoginDbFailure);
        return;
    }

    // 제안값일 뿐이다: 같은 이름 동시 생성이면 한쪽만 INSERT 되고 확정값은 SP 가 돌려준다.
    const auto requestedPlayerId = Core::Ruid::Create();

    AutoSpCommands autoSpCommands(clientSessionId, true,
        this, &LoginProcessor::OnPlayerCreated, requestedPlayerId, playerName, password, characterClass);

    autoSpCommands.Add(Core::DbCommand{"dbo.usp_players_upsert",
                                       {requestedPlayerId, playerName, std::move(storedHash), std::to_underlying(characterClass)}});
}

void LoginProcessor::OnPlayerCreated(const Core::RUID requestedPlayerId, const std::string& playerName,
                                     const std::string& password, const Common::ECharacterClass characterClass,
                                     const uint64_t ownerId, const bool succeeded, const Core::DbResult& dbResult)
{
    const auto clientSessionId = static_cast<Core::SessionId>(ownerId);

    if (!succeeded)
    {
        PostFailure(clientSessionId, EErrorCode::LoginDbFailure);
        return;
    }

    const auto* const row = Core::FirstRow(dbResult);
    const auto confirmedPlayerId = row != nullptr ? Core::GetInt64(*row, 0) : std::nullopt;
    if (!confirmedPlayerId)
    {
        LOG.Error(ELogCategory::Db, "usp_players_upsert가 player_id를 돌려주지 않았다")
            .KV("ClientSessionId", clientSessionId);
        PostFailure(clientSessionId, EErrorCode::LoginDbFailure);
        return;
    }

    // 확정값이 다르면 다른 연결이 먼저 만든 행이다: 그대로 적재하면 비밀번호 확인 없이 남의 계정으로 들어가므로
    // 조회부터 다시 한다(이제 행이 있어 생성으로 다시 오지 않는다).
    if (*confirmedPlayerId != requestedPlayerId)
    {
        LOG.Info(ELogCategory::Db, "같은 이름이 동시에 생성됨, 비밀번호 확인부터 다시 한다")
            .KV("ClientSessionId", clientSessionId).KV("PlayerId", *confirmedPlayerId)
            .KV("RequestedPlayerId", requestedPlayerId);
        SelectPlayer(clientSessionId, playerName, password, characterClass);
        return;
    }

    LOG.Info(ELogCategory::Db, "플레이어 자동 생성 완료")
        .KV("ClientSessionId", clientSessionId).KV("PlayerId", *confirmedPlayerId)
        .KV("RequestedPlayerId", requestedPlayerId).KV("Class", Common::ClassKeyOf(characterClass));

    // 새 플레이어도 적재를 건너뛰지 않는다: 그 가정은 지급 로직이 생기면 깨진다(직업·레벨 행도 여기서 읽는다).
    LoadPlayerContent(clientSessionId, *confirmedPlayerId);
}

void LoginProcessor::LoadPlayerContent(const Core::SessionId clientSessionId, const Core::RUID playerId,
                                       const std::optional<Common::BotToken>& offlineToken)
{
    if (RefuseOfflineLoginWithoutTicket(clientSessionId, playerId, offlineToken))
    {
        return;
    }
    // 앞선 접속이 표에서 빠지기 전이면 받지 않는다: 그 접속의 마지막 변경이 아직 존 링크·World 레인 위에 있을 수 있어
    // 지금 읽으면 옛 상태를 캐시에 올린다. 퇴장 완료는 보통 왕복 한 번이라 클라이언트가 다시 보내면 된다.
    if (RefusePreviousConnection(clientSessionId, playerId))
    {
        return;
    }

    // playerId 의 DB 레인에서 읽는다: UnitOfWork 쓰기와 같은 줄에 서야 앞선 접속이 남긴 쓰기가 끝난 뒤에 읽는다
    // (아니면 재접속이 빠를 때 옛 잔액·우편을 캐시에 올린다). 로그인 단계 순서는 콜백 사슬이 지켜 주인을 바꿔도 겹치지 않는다.
    AutoSpCommands autoSpCommands(static_cast<uint64_t>(playerId), false,
        this, &LoginProcessor::OnPlayerLoaded, clientSessionId, playerId, offlineToken);

    autoSpCommands.Add(Core::DbCommand{"dbo.usp_players_load", {playerId}});
}

// 오프라인 로그인은 같은 계정 규칙(앞 접속 끊기)보다 토큰을 먼저 본다: 유저가 먼저 들어와 토큰을 지웠으면 봇은 유저를 건드리지 않고 끝난다.
// 인증 확정 앞은 playerId DB 레인이라 유저의 CancelTicket 과 순서가 정해진다. 재현: WorldOfflineTest.BotLoadQueuedBehindTheUsersLoginDoesNotCutTheUser
bool LoginProcessor::RefuseOfflineLoginWithoutTicket(const Core::SessionId clientSessionId, const Core::RUID playerId,
                                                     const std::optional<Common::BotToken>& offlineToken)
{
    if (!offlineToken || _botRegistry.PeekTicket(Common::PlayerId{playerId}, *offlineToken, _keepAlive.Now()))
    {
        return false;
    }
    PostFailure(clientSessionId, EErrorCode::LoginOfflineTokenInvalid);
    return true;
}

void LoginProcessor::OnPlayerLoaded(const Core::SessionId clientSessionId, const Core::RUID playerId,
                                    const std::optional<Common::BotToken>& offlineToken,
                                    const uint64_t /*ownerId*/, const bool succeeded, const Core::DbResult& dbResult)
{
    if (!succeeded)
    {
        // 빈 캐시로 들여보내면 다음 쓰기(재화는 절대값 UPDATE)가 DB 의 실제 값을 덮어쓴다.
        PostFailure(clientSessionId, EErrorCode::LoginDbFailure);
        return;
    }

    // DB 레인에서 바로 캐시에 채운다(인증 플래그 전이라 다른 레인이 안 본다, PlayerInfo::LoadFrom 주석).
    const auto player = _playerManager->Get(clientSessionId);
    if (!player)
    {
        LOG.Info(ELogCategory::Gateway, "콘텐츠 적재 중 접속이 끊겼다")
            .KV("ClientSessionId", clientSessionId).KV("PlayerId", playerId);
        return;
    }

    // 인증 확정 직전에 한 번 더 본다: 동시 로그인은 둘 다 적재 전 검사를 지나지만, 여기는 playerId DB 레인이라 같은 계정끼리
    // 줄을 서고 색인(CompleteAuth)도 여기서만 걸어 뒤에 온 쪽이 앞 접속을 본다.
    // 재현: WorldFlowTest.SimultaneousLoginsOfTheSameAccountDoNotBothEnter
    if (RefuseOfflineLoginWithoutTicket(clientSessionId, playerId, offlineToken)
        || RefusePreviousConnection(clientSessionId, playerId))
    {
        return;
    }

    if (!player->LoadFrom(dbResult))
    {
        PostFailure(clientSessionId, EErrorCode::LoginDbFailure);
        return;
    }

    // 토큰은 여기서 쓴다: 앞선 접속 때문에 306 으로 돌아간 시도는 토큰을 남겨 다시 올 수 있고, 같은 토큰의 두 시도는
    // 같은 playerId DB 레인에 줄 서 하나만 여기를 지난다. 재현: WorldOfflineTest.TokenIsSingleUse
    if (offlineToken && !_botRegistry.TryConsumeTicket(Common::PlayerId{playerId}, *offlineToken, _keepAlive.Now()))
    {
        PostFailure(clientSessionId, EErrorCode::LoginOfflineTokenInvalid);
        return;
    }
    player->botKind = offlineToken ? Common::EBotKind::Offline
                    : _botRegistry.IsDevBot(player->playerName, player->devBotProof) ? Common::EBotKind::Dev
                                                                     : Common::EBotKind::None;

    // 인증 플래그보다 먼저 쓴다: 플래그를 본 TIMER 가 새 시각도 보게(PlayerInfo::TouchReceive 주석).
    player->TouchReceive(_keepAlive.Now());

    // 여기서 주인이 playerId 로 바뀐다(PostSuccess 도 같은 주인).
    const auto authResult = _playerManager.WLock()->CompleteAuth(player, Common::PlayerId{playerId});
    if (authResult == PlayerManager::EAuthResult::Disconnected)
    {
        LOG.Info(ELogCategory::Gateway, "인증 확정 직전에 접속이 끊겼다")
            .KV("ClientSessionId", clientSessionId).KV("PlayerId", playerId);
        return;
    }
    if (authResult == PlayerManager::EAuthResult::PlayerIdTaken)
    {
        // 버그 신호다: 위 검사와 같은 playerId DB 레인이라 끼어들 수 없으니, 찍히면 다른 레인에서 색인을 건 경로가 생긴 것이다.
        // 옛 접속은 끊지 않는다(누구인지 이 레인이 확정할 수 없다).
        LOG.Error(ELogCategory::Gateway, "인증 확정 때 그 playerId 가 이미 다른 접속에 색인돼 있다, 로그인을 거절")
            .KV("ClientSessionId", clientSessionId).KV("PlayerId", playerId);
        PostFailure(clientSessionId, EErrorCode::LoginPreviousSessionClosing);
        return;
    }

    if (!offlineToken)
    {
        // 유저가 봇보다 먼저 들어왔다: 남은 토큰을 쓰면 늦게 온 봇이 같은 계정 규칙으로 유저를 밀어낸다.
        // 같은 playerId DB 레인이라 TryConsumeTicket 과 겹치지 않는다. 재현: WorldOfflineTest.UserLoginBeforeTheBotCancelsTheUnusedToken
        _botRegistry.CancelTicket(Common::PlayerId{playerId});
    }

    LOG.Info(ELogCategory::Db, "플레이어 콘텐츠 적재")
        .KV("ClientSessionId", clientSessionId).KV("PlayerId", playerId)
        .KV("Mails", player->mailCache.Count()).KV("Currencies", player->currencyCache.Count())
        .KV("Items", player->itemCache.Count()).KV("Class", Common::ClassKeyOf(player->characterClass));

    PostSuccess(playerId);
}

bool LoginProcessor::RefusePreviousConnection(const Core::SessionId clientSessionId, const Core::RUID playerId)
{
    const auto previous = _playerManager->Get(Common::PlayerId{playerId});
    if (!previous || previous->clientSessionId == clientSessionId)
    {
        return false;
    }

    // 같은 계정의 두 접속을 함께 살리지 않는다: 존은 playerId 하나에 Player 하나라 새 접속이 옛 Player 를 쓰고 옛 접속 퇴장이 그것을 지운다.
    // 보낼지는 exchange 결과로 정한다(TryMarkDisconnectRequested): 무패킷 시간 초과(그 사람 BASIC)와 겹쳐도 하나만 보낸다.
    const bool cut = !previous->IsLeaving() && previous->gatewaySession && previous->TryMarkDisconnectRequested();
    if (cut)
    {
        Common::SendPacket(previous->gatewaySession,
                           Common::W2GDisconnectClient{.clientSessionId = static_cast<uint64_t>(previous->clientSessionId)});
    }

    LOG.Info(ELogCategory::Gateway, "같은 계정의 앞선 접속이 남아 있어 로그인을 잠시 거절")
        .KV("ClientSessionId", clientSessionId).KV("PlayerId", playerId)
        .KV("PreviousClientSessionId", previous->clientSessionId).KV("CutPrevious", cut);
    PostFailure(clientSessionId, EErrorCode::LoginPreviousSessionClosing);
    return true;
}

void LoginProcessor::PostFailure(const Core::SessionId clientSessionId, const EErrorCode errorCode)
{
    // 전송뿐이지만 BASIC 을 거친다: 결말이 같은 레인에서 나가야 클라이언트가 받는 순서가 흔들리지 않는다.
    Core::PushMsg<Core::EProducerType::Basic>(
        EWorldMsg::LoginFailure, GetProcessorId(), Core::OwnerId{static_cast<int64_t>(clientSessionId)},
        LoginFailureBody{errorCode});
}

void LoginProcessor::OnLoginFailure(const Core::OwnerId& owner, const LoginFailureBody& body)
{
    const auto clientSessionId = static_cast<Core::SessionId>(owner.value);

    const auto client = _playerManager->Get(clientSessionId);
    if (!client)
    {
        return;
    }

    // 모든 실패가 여기 모여 loginInProgress 를 내리므로 같은 연결로 다시 시도할 수 있다.
    // 시각을 다시 센다: 로그인 패킷 시각 그대로면 DB 가 느릴 때 실패 응답과 거의 같이 끊겨 다시 시도할 틈이 없다.
    client->loginInProgress = false;
    client->TouchReceive(_keepAlive.Now());

    SendLoginResult(client->gatewaySession, clientSessionId, body.errorCode, 0, {});
}

void LoginProcessor::PostSuccess(const Core::RUID playerId)
{
    // 주인이 playerId 다: 인증 뒤 그 사람의 게임 패킷도 playerId 레인으로 오므로 clientSessionId 로 보내면 입장 처리와 겹친다.
    Core::PushMsg<Core::EProducerType::Basic>(
        EWorldMsg::LoginSuccess, Ids().main, Core::OwnerId{playerId},
        LoginSuccessBody{playerId});
}
