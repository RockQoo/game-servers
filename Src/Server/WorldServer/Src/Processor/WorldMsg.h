#pragma once

#include "Server/Core/Src/Base/BasicTypes.h"
#include "Server/Core/Src/Base/RUID.h"
#include "Server/Core/Src/Network/Session.h"
#include "Server/Core/Src/Pipeline/Types.h"
#include "Server/Common/Src/CurrencyType.h"
#include "Server/Common/Src/ErrorCode.h"
#include "Server/Common/Src/Ids.h"
#include "Server/Common/Src/MailInfo.h"
#include "Server/Common/Src/PacketId.h"

// 핸들러 표가 PacketId 와 같은 키 공간을 쓴다: PacketId(uint16)와 겹치지 않게 0x10000 부터.
enum class EWorldMsg : uint32_t
{
    // ── 게이트웨이 링크 ───────────────────────────────────────────────────────
    // owner = 게이트웨이 세션 id(껍질 전). I/O 스레드에서 주인을 뽑지 않는 이유: 홉은 하나 줄지만 소켓 수신 전체가
    // PlayerManager 잠금 하나를 지나 처리량이 2.7배 떨어졌다(측정).
    OnRecvStream = 0x10000,

    // owner = clientSessionId 또는 playerId. 프로세서가 아니라 스레드를 바꾸려고 다시 넣는다.
    FromClientStream,

    // ── 존 링크 ───────────────────────────────────────────────────────────────
    // owner = 존 세션 id. 같은 이유로 2단이다.
    OnRecvZoneStream,

    // owner = playerId.
    FromZoneStream,

    // owner = 링크 세션 id(body 없음).
    OnZoneLinkClosed,

    // owner = 그 Gateway 세션 id: 링크 수신과 같은 레인이라 끊기기 전에 받은 패킷이 다 넘어간 뒤에 처리된다.
    OnGatewayLinkClosed,

    // ── BotServer 링크 ────────────────────────────────────────────────────────
    // owner = 그 링크 세션 id(열림·수신·닫힘이 같은 레인이라 순서대로).
    OnBotLinkOpened,
    OnRecvBotStream,
    OnBotLinkClosed,

    // ── DB 레인 ───────────────────────────────────────────────────────────────
    // owner = playerId 가 원칙(DbProcessor::Execute).
    DbExecute,
    DbInvoke,

    // ── 로그인 (DB 레인 -> BASIC 레인 되돌림) ─────────────────────────────────
    // 실패는 owner = clientSessionId(LoginProcessor), 성공은 owner = playerId(BasicProcessor, 존 입장이라 등록부 주인 몫).
    // 성공이 playerId 인 이유는 LoginProcessor::PostSuccess 주석.
    LoginFailure,
    LoginSuccess,

    // ── 무패킷 시간 초과 (TIMER 레인 -> BASIC 레인 두 단계) ─────────────────────
    // owner = Gateway 세션 id. 클라이언트 패킷과 같은 FIFO 를 지나야 이미 줄 선 그 사람의 패킷이 먼저 시각을 갱신한다(후보가 앞지르지 않게).
    KeepAliveCandidate,
    // owner = 그 사람의 주인(불변 규칙 3, 본문 owner).
    KeepAliveExpired,

    // ── TIMER 레인 ────────────────────────────────────────────────────────────
    // owner = 고정 상수(만기에는 주인이 없다).
    TimerShortTick,
    TimerLongTick,
    TimerKeepAliveTick,

};

// 주인이 없는 전역 작업을 한 스레드로 모는 키: owner 없는 경로는 만들지 않는다.
inline constexpr uint64_t kGlobalQueryKey = 1;

// 세션을 shared_ptr 로 들어 메시지가 큐에 있는 동안 그 연결이 죽지 않는다.
struct RecvStreamBody final
{
    Core::Session::SPtr session;
    PacketId packetId{};
    std::vector<byte> payload;
};

// playerId 하나뿐이다: 캐시는 이미 채워져 받는 쪽이 등록부에서 꺼낸다(실으면 콘텐츠마다 필드가 늘고 한 번 더 복사된다).
struct LoginSuccessBody final
{
    Core::RUID playerId{};
};

struct LoginFailureBody final
{
    Common::EErrorCode errorCode{};
};

// 받는 쪽은 고를 때의 접속(clientSessionId)으로 찾는다: playerId 색인은 같은 계정 재로그인 뒤 새 접속을 가리켜 옛 접속을 못 끊는다.
// owner 는 TIMER 가 고를 때 정한 그 사람 레인 주인. beforeLogin 이면 메시지가 clientSessionId 레인에 있다: 받는 쪽은 그 레인에서
// 읽어도 되는 값만 본다(loginInProgress 는 그 레인 전용, 로그인 뒤 사람은 playerId 레인 전용).
struct KeepAliveExpiredBody final
{
    Core::SessionId clientSessionId{};
    bool beforeLogin{};
    Core::OwnerId owner{};
};
