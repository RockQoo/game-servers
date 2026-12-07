#pragma once

#include "Server/Core/Src/Base/RUID.h"
#include "Server/Core/Src/Network/SessionId.h"
#include "Server/Core/Src/Network/Session.h"
#include "Server/Core/Src/Packet/PacketDispatcher.h"
#include "Server/Core/Src/Pipeline/MessageProcessor.h"
#include "Processor/WorldMsg.h"
#include "App/WorldConfig.h"
#include "Server/Common/Src/ErrorCode.h"
#include "Server/Common/Src/PacketId.h"
#include "Server/Common/Src/Packet/LoginPackets.h"
#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Core/Src/Db/DbCommand.h"
#include "Processor/DbProcessor.h"
#include "World/KeepAlive.h"
#include "World/PlayerManager.h"


// C2W 대역(로그인)의 처리기. **IPacketHandler가 아니다** -- 자기 포트를 갖는 게 아니라, 클라이언트 패킷이 Gateway 릴레이 봉투에 실려 들어오므로 BasicProcessor가
// 봉투를 열어 **같은 레인에서 그대로** 넘긴다.
//
// **스레드 규약이 이 클래스의 전부다.** 한 번의 로그인이 레인을 세 번 갈아타지만,
// **주인은 처음부터 끝까지 clientSessionId 하나다**:
//
//   BASIC(Login, owner=clientSessionId)   패킷 파싱 / 중복 로그인 거절
//     -> DB(Db,    owner=clientSessionId) usp_players_select + 비밀번호 검증
//                                         없으면 RUID 발급 + usp_players_upsert (자동 생성, 요청의 직업으로)
//                                         없는데 직업을 안 골랐으면 LoginClassRequired 로 끝(클라이언트가 골라 다시 보낸다)
//     -> DB(Db,    owner=clientSessionId) usp_players_load -- 우편/재화를 **캐시에 직접 적재**
//                                         + CompleteAuth (여기서 주인이 playerId 로 바뀐다)
//     -> BASIC(Basic, owner=**playerId**)  **BasicProcessor**가 존을 정해 입장시킨다
//
// **playerId를 알게 된 뒤에도 주인을 바꾸지 않는 이유**: 중간에 갈아타면 그 지점부터 앞
// 구간과 직렬화가 끊겨, 같은 세션의 로그인 단계들이 서로 다른 레인에서 겹친다. 존 입장
// 뒤의 UnitOfWork만 playerId가 주인이다(BasicProcessor) -- 그건 세션이 아니라 그 플레이어에
// 묶이는 일이라 재접속해도 같은 레인을 유지해야 하고, 로그인은 그 세션 안에서만 의미가 있다.
//
// **결말이 둘로 갈린다.** 실패는 여기서 결과 패킷만 보내면 끝이지만, 성공은 콘텐츠를 캐시에
// 채우고 인증을 확정한 뒤(둘 다 여기서 한다) 존에 입장시켜야 한다 -- 존 링크 등록부를 가진
// 쪽이 BasicProcessor 라 **입장만** 그쪽으로 넘긴다.
//
// DB 왕복이 **반드시 DB 그룹**이어야 하는 이유: 쿼리 한 번이 BASIC 레인에 걸리면 그 레인에
// 배정된 모든 플레이어의 패킷이 그동안 멈춘다(Src/Server/Config/world.cfg의 db_threads 주석).

// 디스패처가 핸들러에 넘기는 것. BasicProcessor가 릴레이 봉투에서 꺼낸 둘이다 -- 다른
// 처리기들은 세션 하나로 충분해서 TContext가 Session::SPtr인데, 여기는 봉투 안의
// clientSessionId가 따로 있어 묶어서 넘긴다.
struct LoginContext
{
    Core::Session::SPtr gatewaySession;
    Core::SessionId clientSessionId;
};

class LoginProcessor final : public Core::MessageProcessor
{
public:
    // keepAlive: 무패킷 시간 초과의 시계. 로그인의 결말(실패 응답·인증 확정 직전)에서 마지막 수신 시각을 다시 센다 -- DB 가 느려도
    //            결말 직후 끊지 않게(PlayerInfo::TouchReceive 주석). App 이 소유하고 Basic·Timer 와 같이 빌려 쓴다.
    // limits: 이름·비밀번호 길이 상한(world.cfg login.*). 기본값은 LoginLimits(App/WorldConfig.h)에 있다.
    LoginProcessor(PlayerManager::RwLocked& playerManager, const KeepAlivePolicy& keepAlive, const LoginLimits& limits = {});

    [[nodiscard]] std::string_view Name() const override { return "Login"; }
    void RegistHandler() override;

    // BasicProcessor가 봉투 안 id의 방향이 C2W일 때 부른다.
    // **BASIC 레인에서 불린다** -- I/O 스레드가 아니고, 그 사람의 레인 그대로다.
    void HandleClientPacket(const Core::Session::SPtr& gatewaySession,
                            const Core::SessionId clientSessionId, const PacketId packetId,
                            const std::span<const byte> payload);

private:
    // 이 처리기가 받는 C2W 패킷 목록. 생성자 다음에 둔다.
    void Register();

    void HandleLogin(const LoginContext& context, const Common::C2WLogin& packet);

    // 아래 셋은 **DB 레인**에서 불린다(DbProcessor의 콜백). 인증 상태를 세우지 않고,
    // 결말만 PostFailure/PostSuccess로 BASIC에 되던진다.
    //
    // **ownerId 앞은 호출부가 묶어 보낸 것이고, ownerId 뒤는 DB 레인이 채운다.** 이름과
    // 비밀번호는 요청마다 묶는다 -- 비밀번호는 어디에도 저장되지 않고, 이름을
    // PlayerManager에서 다시 읽으면 같은 연결의 다음 요청이 덮어쓴 값을 볼 수 있다.
    //
    // 직업(characterClass)도 요청마다 묶는다 -- 새로 만들 때만 쓰고, None 이면 만들지 않고 고르라고 돌려준다.
    void SelectPlayer(const Core::SessionId clientSessionId, const std::string& playerName,
                      const std::string& password, const Common::ECharacterClass characterClass);
    void OnPlayerSelected(const std::string& playerName, const std::string& password,
                          const Common::ECharacterClass characterClass,
                          const uint64_t ownerId, const bool succeeded, const Core::DbResult& dbResult);

    // 그 이름의 플레이어가 없을 때 그 자리에서 만든다. **실패가 아니라 정상 경로다.**
    // 동시 생성에서 진 쪽은 비밀번호 확인부터 다시 하도록 이름과 비밀번호를 끝까지 나른다.
    void CreatePlayer(const Core::SessionId clientSessionId, const std::string& playerName,
                      const std::string& password, const Common::ECharacterClass characterClass);
    void OnPlayerCreated(const Core::RUID requestedPlayerId, const std::string& playerName,
                         const std::string& password, const Common::ECharacterClass characterClass,
                         const uint64_t ownerId, const bool succeeded, const Core::DbResult& dbResult);

    // playerId가 확정된 뒤 우편/재화를 적재한다. **이 단계만 playerId 의 DB 레인에서 돈다**
    // (앞선 접속의 쓰기 뒤에 읽으려고). 그래서 ownerId 대신 묶어 보낸 clientSessionId 를 쓴다.
    void LoadPlayerContent(const Core::SessionId clientSessionId, const Core::RUID playerId);
    void OnPlayerLoaded(const Core::SessionId clientSessionId, const Core::RUID playerId,
                        const uint64_t ownerId, const bool succeeded, const Core::DbResult& dbResult);

    // 같은 계정의 다른 접속이 표에 남아 있으면 이 로그인을 LoginPreviousSessionClosing 으로 거절하고 true. 그 접속이 아직 떠나는 중도
    // 끊기 요청 뒤도 아니면 Gateway 에 끊기를 지시한다(새 로그인이 옛 접속을 밀어낸다, 4차 리뷰 C1-01). 적재 전과 인증 확정 직전에 본다.
    [[nodiscard]] bool RefusePreviousConnection(const Core::SessionId clientSessionId, const Core::RUID playerId);

    // DB 레인에서 불려 BASIC 레인으로 결말을 되돌린다. 성공은 BasicProcessor가 받으므로
    // 여기 남는 것은 실패뿐이다.
    void PostFailure(const Core::SessionId clientSessionId, const EErrorCode errorCode);
    void PostSuccess(const Core::RUID playerId);

    void OnLoginFailure(const Core::OwnerId& owner, const LoginFailureBody& body);

    // 이름·비밀번호 길이 상한(world.cfg login.*, 근거는 LoginLimits 주석). 생성 뒤 읽기만 한다.
    const LoginLimits _limits;

    const KeepAlivePolicy& _keepAlive;

    // **BasicProcessor가 소유하는 등록부를 빌려 쓴다.** 여기서 하는 일은 조회와, 로그인
    // 시도에 딸린 이름 기록(BeginLogin)까지다.
    PlayerManager::RwLocked& _playerManager;

    // 등록은 생성자에서 끝나고 이후로는 읽기 전용이라, 여러 BASIC 레인 스레드가 동시에
    // Dispatch해도 안전하다.
    Core::PacketDispatcher<PacketId, LoginContext> _clientDispatcher;
};
