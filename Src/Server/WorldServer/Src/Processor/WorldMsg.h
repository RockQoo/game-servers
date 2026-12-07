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

// 레인 사이를 오가는 **내부 메시지 id**.
//
// 프로세서의 핸들러 표는 키가 `uint32` 하나뿐이고 **PacketId와 같은 공간을 쓴다**(한 프로세서가
// 내부 메시지와 클라 패킷을 같은 표로 받는다). PacketId는 1000 단위 대역이라 0x10000부터 쓰면
// 겹칠 일이 없다.
enum class EWorldMsg : uint32_t
{
    // ── 게이트웨이 링크 ───────────────────────────────────────────────────────
    // 프로액터(소켓 스레드) -> BASIC. **owner = 게이트웨이 세션 id.** 아직 껍질을 안 깠다.
    // 이 단계의 병렬도는 붙어 있는 게이트웨이 프로세스 수까지다.
    //
    // **주인을 여기서 뽑지 않는 이유는 측정으로 정해졌다.** I/O 스레드에서 PlayerManager 를
    // 읽어 주인을 정하면 홉이 하나 줄지만, 소켓 수신 전체가 그 표의 락 하나를 통과하게 되어
    // 오히려 크게 느려진다(실측 처리량 2.7배 저하).
    OnRecvStream = 0x10000,

    // BASIC -> BASIC(자기 자신). **owner = clientSessionId 또는 playerId.** 껍질을 깐 뒤라
    // 여기서 비로소 접속자 수만큼 갈라진다. 프로세서를 바꾸는 게 아니라 **스레드를 바꾸려고**
    // 다시 넣는다.
    FromClientStream,

    // ── 존 링크 ───────────────────────────────────────────────────────────────
    // 프로액터 -> BASIC. **owner = 존 세션 id.** 같은 이유로 여기도 2단이다.
    OnRecvZoneStream,

    // BASIC -> BASIC(자기 자신). **owner = 패킷마다 다르다**(playerId 또는 zoneId).
    FromZoneStream,

    // 링크가 끊겼다. **owner = 링크 세션 id.** body 없음 -- 주인이 곧 끊긴 세션이다.
    OnZoneLinkClosed,

    // Gateway 링크가 끊겼다. **owner = 그 Gateway 세션 id** -- 그 링크의 수신(OnRecvStream)과 같은
    // 레인이라, 끊기기 전에 받은 패킷이 모두 각자의 레인으로 넘어간 뒤에 처리된다.
    OnGatewayLinkClosed,

    // ── DB 레인 ───────────────────────────────────────────────────────────────
    // **owner = playerId**(플레이어 단위 직렬화). 재접속으로 세션이 바뀌어도 한 사람의 쓰기가
    // 도착 순서대로 처리된다.
    DbExecute,   // SP 목록 실행 + 실패 정책
    DbInvoke,    // SP가 아닌 일을 블로킹 허용 레인에서 돌린다

    // ── 로그인 (DB 레인 -> BASIC 레인 되돌림) ─────────────────────────────────
    // **owner = clientSessionId.** 로그인의 모든 결말이 같은 레인에서 나가야 클라이언트가
    // 받는 순서가 흔들리지 않는다.
    //
    // 실패는 LoginProcessor가 받아 결과 패킷만 보내고, **성공은 BasicProcessor가 받는다**
    // -- 캐시를 채우고 존에 입장시키는 일이라 등록부의 주인이 해야 한다.
    LoginFailure,
    LoginSuccess,

    // ── 무패킷 시간 초과 (TIMER 레인 -> BASIC 레인 두 단계) ─────────────────────
    // 클라이언트 패킷과 같은 두 단계를 탄다(2차 리뷰 C1-02). TIMER 가 훑어 고른 "끊을 후보"를 먼저 그 사람의 Gateway 단계 레인
    // (**owner = Gateway 세션 id**, G2WHandler 가 수신을 넣는 레인)에 넣고, 그 레인이 그 사람 레인으로 넘긴다. 같은 FIFO 를 지나므로
    // World 가 이미 받아 그 레인에 줄 서 있던 그 사람의 패킷이 항상 먼저 사람 레인에 들어가 시각을 갱신한다 -- 후보가 앞지르지 않는다.
    KeepAliveCandidate,
    // **owner = 그 사람의 주인**(로그인 전 clientSessionId / 뒤 playerId, 불변 규칙 3, 본문 owner). 받는 쪽이 같은 판정을 다시 하고
    // Gateway 에 끊기를 지시한다(BasicProcessor::OnKeepAliveExpired). 두 메시지 모두 본문 KeepAliveExpiredBody.
    KeepAliveExpired,

    // ── TIMER 레인 ────────────────────────────────────────────────────────────
    // 만기 통지. **owner = 고정 상수** -- 만기에는 주인이 없다.
    TimerShortTick,
    TimerLongTick,
    TimerKeepAliveTick,   // 무패킷 시간 초과 검사(world.cfg keepalive.check_interval_ms 마다)

};

// 주인이 없는 전역 작업을 한 스레드로 몰 때 쓰는 고정 키.
// **owner 없는 경로를 만들지 않는 것이 규약이다** -- 모든 메시지가 주인을 갖는다.
inline constexpr uint64_t kGlobalQueryKey = 1;

// `OnRecvStream` / `FromClientStream`의 본문.
//
// 직렬화하지 않고 통째로 싣는다 -- 같은 프로세스 안이라 Session::SPtr도 그대로 간다.
// 세션을 shared_ptr로 들고 있으므로 **메시지가 큐에 있는 동안 그 연결이 죽지 않는다.**
struct RecvStreamBody final
{
    Core::Session::SPtr session;
    PacketId packetId{};
    std::vector<byte> payload;
};

// `LoginSuccess`의 본문. **DB 레인(LoginProcessor) -> BASIC 레인(BasicProcessor).**
//
// **playerId 하나뿐이고, 콘텐츠가 늘어도 늘지 않는다.** 우편·재화는 DB 레인이 이미 캐시에
// 채워 놓았으므로 받는 쪽이 등록부에서 꺼낸다 -- 여기 실으면 콘텐츠 수만큼 필드가 늘고,
// 본문이 const 라 받는 쪽에서 한 번 더 복사된다.
struct LoginSuccessBody final
{
    Core::RUID playerId{};
};

// `LoginFailure`의 본문. 같은 이유로 errorCode 하나뿐이다.
struct LoginFailureBody final
{
    Common::EErrorCode errorCode{};
};

// `KeepAliveCandidate`·`KeepAliveExpired`의 본문. **TIMER 레인 -> Gateway 단계 레인 -> 그 사람 레인(owner).** 고를 때 본 접속(clientSessionId)을
// 싣고, 받는 쪽은 그 접속으로 사람을 찾는다 -- 같은 계정이 다른 접속으로 다시 들어와 playerId 색인이 새 접속을 가리켜도 옛 접속을 찾아
// 끊고, 새 접속은 건드리지 않는다(2차 리뷰 C1-01). 옛 접속과 새 접속은 playerId 가 같아 같은 레인이다.
// owner: 그 사람 레인의 주인. TIMER 가 고를 때 정한다(로그인 전 clientSessionId / 뒤 playerId). Gateway 단계 레인이 이 값으로 넘긴다.
// beforeLogin: TIMER 가 고를 때 인증 전이었다 = 이 메시지는 clientSessionId 레인에 있다. 받는 쪽은 이 레인에서 읽어도 되는 것만 본다
// (로그인 전 연결의 loginInProgress 는 clientSessionId 레인 전용, 로그인 뒤 사람은 playerId 레인 전용).
struct KeepAliveExpiredBody final
{
    Core::SessionId clientSessionId{};
    bool beforeLogin{};
    Core::OwnerId owner{};
};
