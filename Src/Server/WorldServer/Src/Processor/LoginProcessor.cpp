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
#include "Server/Common/Src/Packet/LoginPackets.h"
#include "Server/Common/Src/Packet/Wire.h"

LoginProcessor::LoginProcessor(PlayerManager::RwLocked& playerManager, const KeepAlivePolicy& keepAlive,
                               const LoginLimits& limits)
    : _limits(limits)
    , _keepAlive(keepAlive)
    , _playerManager(playerManager)
{
}

// AddProcessor가 기동 때 한 번 부른다. **DB 레인에서 되돌아오는 실패 하나**가 레인 사이
// 메시지이고, C2W 패킷 표는 아래 Register()가 채운다.
namespace
{
    // UTF-8 문자열이 UTF-16(NVARCHAR) 몇 글자인지. 잘못된 UTF-8 이면 0 이다.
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
}

void LoginProcessor::HandleClientPacket(const Core::Session::SPtr& gatewaySession,
                                        const Core::SessionId clientSessionId, const PacketId packetId,
                                        const std::span<const byte> payload)
{
    if (!_clientDispatcher.HasHandler(packetId))
    {
        // 이 빌드가 모르는 C2W id. 조작이거나 클라이언트가 앞서 나간 것이라 버리기만 한다.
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

    // 형식 검증은 디스패치 앞에서 끝났다 -- 여기 남는 판단은 **내용이 타당한가**뿐이다.
    const auto& playerName = packet.playerName;
    const auto& password = packet.password;

    // 직업은 "안 골랐다"(None)와 고를 수 있는 직업만 받는다. 모르는 값을 그대로 두면 DB CHECK 에 걸려 DB 실패로 보인다.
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
        // G2WClientConnected보다 먼저 도착할 수는 없다 -- 둘 다 owner가 clientSessionId라
        // 같은 레인에서 순서대로 처리된다. 그래도 찍히면 그 전제가 깨진 것이니 남긴다.
        LOG.Warning(ELogCategory::Gateway, "등록되지 않은 세션의 로그인 시도")
            .KV("ClientSessionId", clientSessionId);
        return;
    }

    if (client->IsAuthenticated())
    {
        SendLoginResult(gatewaySession, clientSessionId, EErrorCode::LoginAlreadyAuthenticated, 0, {});
        return;
    }

    // **같은 연결의 로그인은 한 번에 하나다.** 앞 요청이 DB를 다녀오는 사이에 다음 요청을
    // 받으면 두 요청의 이름과 결과가 섞인다(PlayerInfo::loginInProgress).
    if (client->loginInProgress)
    {
        SendLoginResult(gatewaySession, clientSessionId, EErrorCode::LoginInProgress, 0, {});
        return;
    }
    client->loginInProgress = true;

    // 표가 아니라 그 사람을 고치는 것이라 쓰기 락이 필요 없다(owner 가 이 세션이다).
    client->playerName = playerName;

    // 스코프를 벗어나는 순간 DB 그룹으로 나간다(AutoSpCommands는 소멸자에서 넘긴다).
    //
    // **로그인 경로의 주인은 처음부터 끝까지 clientSessionId다.** 지금은 아직 playerId를
    // 모르고, 알게 된 뒤에도 바꾸지 않는다 -- 중간에 갈아타면 그 지점부터 앞 구간과
    // 직렬화가 끊겨서, 같은 세션의 로그인 단계들이 서로 다른 레인에서 겹친다.
    //
    // **이름과 비밀번호를 요청에 묶어 보낸다.** 비밀번호는 어디에도 저장되지 않고, 이름은
    // 이 요청이 조회한 바로 그 값이어야 한다. 직업도 이 요청의 것이다(새로 만들 때만 쓴다).
    SelectPlayer(clientSessionId, playerName, password, characterClass);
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

    // 그 이름의 플레이어가 있다 -- 비밀번호를 **서버에서** 비교한다. SP에서 하면 평문이
    // 와이어와 DB 로그에 남는다(Src/Server/Sql/players.sql의 usp_players_select 주석).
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

    // 그 이름이 없다. 만들려면 직업이 있어야 한다 -- 고르지 않은 요청이면 **아무것도 만들지 않고** 고르라고 돌려준다.
    // 실패 경로(OnLoginFailure)로 닫으므로 같은 연결이 직업을 붙여 다시 보낼 수 있다. 그 사이 남이 같은 이름을 만들면
    // 다음 요청은 조회에서 그 행을 찾아 비밀번호부터 본다(여기로 다시 오지 않는다).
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
    // 그 이름의 플레이어가 없다 -> **그 자리에서 만든다.** 실패가 아니라 정상 경로다
    // (Src/Server/Sql/players.sql). 이 서버에는 플레이어와 따로 노는 계정 개념이 없고, 이름 하나가
    // 곧 그 사람이다.
    auto storedHash = HashPassword(password);
    if (storedHash.empty())
    {
        // 빈 해시를 넣으면 그 플레이어는 영원히 로그인할 수 없게 된다 -- 만들지 않고 끊는다.
        LOG.Error(ELogCategory::Db, "비밀번호 해시 생성 실패, 플레이어 생성 중단").KV("PlayerName", playerName);
        PostFailure(clientSessionId, EErrorCode::LoginDbFailure);
        return;
    }

    // playerId는 DB의 IDENTITY가 아니라 여기서 발급한다(Core::Ruid).
    // 같은 이름으로 동시에 첫 로그인이 들어오면 한쪽만 INSERT되고, 그때 실제로 확정된 값은
    // SP가 돌려주므로 이 값은 "제안"일 뿐이다.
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

    // **SP가 돌려준 값을 쓴다.** 동시 첫 로그인에서 진 쪽은 자기가 발급한 id가 들어가지
    // 않았으므로, 제안값을 그대로 쓰면 존재하지 않는 playerId로 게임을 시작하게 된다.
    const auto* const row = Core::FirstRow(dbResult);
    const auto confirmedPlayerId = row != nullptr ? Core::GetInt64(*row, 0) : std::nullopt;
    if (!confirmedPlayerId)
    {
        LOG.Error(ELogCategory::Db, "usp_players_upsert가 player_id를 돌려주지 않았다")
            .KV("ClientSessionId", clientSessionId);
        PostFailure(clientSessionId, EErrorCode::LoginDbFailure);
        return;
    }

    // **확정값이 제안값과 다르면 이 요청이 만든 행이 아니다.** 같은 이름으로 동시에 첫
    // 로그인이 들어와 다른 연결이 먼저 INSERT 한 것이고, 그 행의 비밀번호는 이 요청의 것이
    // 아니다. 여기서 그대로 적재하면 비밀번호 확인 없이 남의 계정으로 들어가므로, 조회부터
    // 다시 해 저장된 해시와 비교하게 한다. 이제 행이 있으므로 다시 생성으로 오지 않는다.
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

    // 방금 만든 플레이어라 우편도 재화도 없다. 그래도 같은 경로를 타게 두는 이유는, 시드로
    // 미리 넣어둔 플레이어나 나중에 지급 로직이 생겼을 때 여기서만 예외가 생기지 않게 하려는
    // 것이다 -- "새 플레이어는 적재를 건너뛴다"가 한 번 들어가면 그 가정이 언젠가 깨진다.
    LoadPlayerContent(clientSessionId, *confirmedPlayerId);
}

void LoginProcessor::LoadPlayerContent(const Core::SessionId clientSessionId, const Core::RUID playerId)
{
    // **같은 계정의 앞선 접속이 표에서 빠지기 전이면 받지 않는다**(살아 있으면 끊는다). 그 접속의 마지막 변경은
    // 아직 존 링크나 World 레인 위에 있을 수 있어서, 지금 읽으면 그 변경이 빠진 옛 상태를 캐시에
    // 올린다. 퇴장 완료(Z2WLeaveZoneDone)는 보통 왕복 한 번이라, 클라이언트가 다시 보내면 된다.
    if (RefusePreviousConnection(clientSessionId, playerId))
    {
        return;
    }

    // **콘텐츠 조회만은 playerId 의 DB 레인에서 한다.** 그 사람의 게임 변경(UnitOfWork)이
    // playerId 를 주인으로 DB 에 쓰이므로, 같은 레인에 줄을 서야 **앞선 접속이 남긴 쓰기가
    // 끝난 뒤에** 읽는다. clientSessionId 레인에서 읽으면 재접속이 빠를 때 아직 큐에 남은 쓰기를
    // 추월해 옛 잔액·우편을 캐시에 올리고, 그 뒤의 변경이 옛 값을 기준으로 저장된다.
    //
    // 로그인 한 건의 순서는 레인이 아니라 콜백 사슬이 지킨다(앞 단계의 콜백이 다음 단계를
    // 연다). 같은 연결의 두 번째 로그인은 loginInProgress 가 막는다. 그래서 여기서 주인을
    // 바꿔도 로그인 단계끼리 겹치지 않는다. clientSessionId 는 콜백에 묶어서 나른다.
    AutoSpCommands autoSpCommands(static_cast<uint64_t>(playerId), false,
        this, &LoginProcessor::OnPlayerLoaded, clientSessionId, playerId);

    autoSpCommands.Add(Core::DbCommand{"dbo.usp_players_load", {playerId}});
}

void LoginProcessor::OnPlayerLoaded(const Core::SessionId clientSessionId, const Core::RUID playerId,
                                    const uint64_t /*ownerId*/, const bool succeeded, const Core::DbResult& dbResult)
{
    if (!succeeded)
    {
        // **적재 실패는 로그인 실패로 끊는다.** 빈 캐시로 들여보내면 그 사람의 우편과 재화가
        // 없는 것으로 보이고, 그 상태에서 뭔가를 쓰면(재화는 절대값 UPDATE다) DB의 실제
        // 값을 덮어써 잔액이 사라진다.
        PostFailure(clientSessionId, EErrorCode::LoginDbFailure);
        return;
    }

    // **DB 레인에서 바로 캐시에 채운다.** 메시지로 실어 보내면 콘텐츠가 늘 때마다 본문
    // 구조체와 그것을 나르는 시그니처가 같이 늘고, 받는 쪽은 본문이 const 라 맵을 한 번 더
    // 복사한다. 여기서 채우면 둘 다 없어진다.
    const auto player = _playerManager->Get(clientSessionId);
    if (!player)
    {
        // DB 를 다녀오는 사이에 끊겼다. 보낼 곳이 없으므로 사실만 남긴다.
        LOG.Info(ELogCategory::Gateway, "콘텐츠 적재 중 접속이 끊겼다")
            .KV("ClientSessionId", clientSessionId).KV("PlayerId", playerId);
        return;
    }

    // **인증 확정 직전에 한 번 더 본다.** 같은 계정의 두 접속이 동시에 로그인하면 둘 다 적재 전 검사(LoadPlayerContent, 각자의
    // clientSessionId DB 레인)를 지난다. 이 콜백은 playerId 의 DB 레인이라 같은 계정끼리 줄을 서고, 색인을 거는 곳(CompleteAuth)도
    // 여기뿐이라 뒤에 온 쪽이 앞 접속을 본다.
    if (RefusePreviousConnection(clientSessionId, playerId))
    {
        return;
    }

    if (!player->LoadFrom(dbResult))
    {
        PostFailure(clientSessionId, EErrorCode::LoginDbFailure);
        return;
    }

    // **무패킷 시간 초과는 인증 확정부터 센다 -- 인증 플래그보다 먼저 쓴다**(리뷰 C1-02). 로그인 패킷 시각 그대로 두면 적재가 timeout 넘게
    // 걸린 로그인에서, 플래그가 선 순간 TIMER 가 "인증됐고 오래 조용함"으로 보고 방금 들어온 사람을 끊는다. 플래그의 release 가 이 값까지
    // 같이 공개하고 TIMER 는 플래그를 먼저 읽는다(PlayerInfo::TouchReceive 주석). BasicProcessor::CompleteLogin 의 갱신은 존 배정 시각이다.
    player->TouchReceive(_keepAlive.Now());

    // **여기가 주인이 바뀌는 지점이다.** 이 줄 뒤로 그 사람의 메시지는 playerId 레인으로
    // 가므로, 아래 PostSuccess 도 같은 주인으로 보내야 순서가 이어진다.
    const auto authResult = _playerManager.WLock()->CompleteAuth(player, Common::PlayerId{playerId});
    if (authResult == PlayerManager::EAuthResult::Disconnected)
    {
        LOG.Info(ELogCategory::Gateway, "인증 확정 직전에 접속이 끊겼다")
            .KV("ClientSessionId", clientSessionId).KV("PlayerId", playerId);
        return;
    }
    if (authResult == PlayerManager::EAuthResult::PlayerIdTaken)
    {
        // **일어나면 안 되는 일(버그 신호)이다**(5차 리뷰 C1-04). 바로 위 검사(RefusePreviousConnection)와 이 호출이 같은 playerId DB 레인이라
        // 그 사이 같은 계정의 다른 CompleteAuth 가 끼지 못한다 -- 찍히면 다른 레인에서 색인을 건 경로가 생긴 것이다. 표는 덮어쓰지 않았고,
        // 이 로그인은 306 으로 돌려 옛 접속이 나간 뒤 다시 하게 한다(옛 접속을 끊지는 않는다: 누구인지 이 레인이 확정할 수 없다).
        LOG.Error(ELogCategory::Gateway, "인증 확정 때 그 playerId 가 이미 다른 접속에 색인돼 있다, 로그인을 거절")
            .KV("ClientSessionId", clientSessionId).KV("PlayerId", playerId);
        PostFailure(clientSessionId, EErrorCode::LoginPreviousSessionClosing);
        return;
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

    // **같은 계정의 두 접속을 함께 살리지 않는다**(4차 리뷰 C1-01). 둘이 같은 존에 들면 존은 playerId 하나에 Player 하나라 새 접속의
    // 입장을 "되돌아온 같은 사람"으로 보고 옛 접속의 Player 를 그대로 쓰고(통지가 옛 접속으로 간다), 옛 접속의 퇴장이 그 Player 를 지운다.
    // 그래서 새 로그인은 옛 접속을 끊고(평소 끊김 -> 두 단계 퇴장) 퇴장이 끝날 때까지 거절한다 -- 기존 "퇴장 중이면 거절" 규칙 그대로다.
    // 끊기는 Gateway 에 소켓만 닫으라는 지시이고 정리는 평소 길이다(무패킷 시간 초과와 같은 지시, BasicProcessor::OnKeepAliveExpired).
    // 끊기 표시(②)가 이미 섰거나 떠나는 중이면 다시 보내지 않는다. 표시는 그 사람 레인이 아닌 여기(DB 레인)서도 세우므로, 세우기 한 번의
    // 결과로 보낼지를 정한다(TryMarkDisconnectRequested -- 무패킷 시간 초과와 겹쳐도 이긴 쪽 하나만 보낸다, 5차 리뷰 C1-02).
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
    // 전송뿐이라 BASIC을 거치지 않아도 되지만, 로그인의 모든 결말이 같은 레인에서 나가야
    // 클라이언트가 받는 순서가 흔들리지 않는다(성공 경로는 존 입장 때문에 반드시 BASIC이다).
    Core::PushMsg<Core::EProducerType::Basic>(
        EWorldMsg::LoginFailure, GetProcessorId(), Core::OwnerId{static_cast<int64_t>(clientSessionId)},
        LoginFailureBody{errorCode});
}

void LoginProcessor::OnLoginFailure(const Core::OwnerId& owner, const LoginFailureBody& body)
{
    const auto clientSessionId = static_cast<Core::SessionId>(owner.value);

    // 게이트웨이 링크는 표에서 꺼낸다 -- 이미 끊긴 세션이면 보낼 곳이 없는 게 맞다.
    const auto client = _playerManager->Get(clientSessionId);
    if (!client)
    {
        return;
    }

    // 실패로 끝난 로그인은 여기서 닫는다. 모든 실패가 이 한 곳으로 모이므로 다시 시도할 수 있다.
    // 무패킷 시간 초과는 이 결말부터 다시 센다 -- 로그인 패킷 시각 그대로면 DB 가 느릴 때 실패 응답과 거의 같이 끊겨 다시 시도할 틈이 없다
    // (직업 고르라는 LoginClassRequired 도 이 길이다). 그 뒤 timeout 동안 조용하면 로그인 전 연결로 끊긴다(KeepAlivePolicy).
    client->loginInProgress = false;
    client->TouchReceive(_keepAlive.Now());

    SendLoginResult(client->gatewaySession, clientSessionId, body.errorCode, 0, {});
}

void LoginProcessor::PostSuccess(const Core::RUID playerId)
{
    // **BasicProcessor로 넘긴다.** 남은 일이 존 배정과 입장 패킷 전송이라, 존 링크 등록부를
    // 가진 쪽이 해야 한다. 캐시는 이미 채워져 있으므로 playerId 하나만 싣는다.
    //
    // **주인이 playerId 다.** 인증 플래그가 방금 섰으니 이 뒤로 그 사람의 게임 패킷도
    // playerId 레인으로 온다 -- 여기서 clientSessionId 로 보내면 입장 처리와 그 사람의
    // 패킷이 서로 다른 레인에서 겹친다.
    Core::PushMsg<Core::EProducerType::Basic>(
        EWorldMsg::LoginSuccess, Ids().main, Core::OwnerId{playerId},
        LoginSuccessBody{playerId});
}
