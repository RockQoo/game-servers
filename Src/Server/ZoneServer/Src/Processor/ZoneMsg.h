#pragma once

#include "Player/Player.h"
#include "Unit/ClientRoute.h"

#include "Server/Core/Src/Base/BasicTypes.h"
#include "Server/Core/Src/Network/SessionId.h"
#include "Server/Core/Src/Network/Session.h"
#include "Server/Common/Src/Ids.h"
#include "Server/Common/Src/PacketId.h"

// 핸들러 표가 PacketId 와 같은 키 공간을 쓴다: PacketId(uint16)와 겹치지 않게 0x10000 부터.
enum class EZoneMsg : uint32_t
{
    // ── 소켓 -> LB ────────────────────────────────────────────────────────────
    // owner = zoneId(봉투 전). 한 존의 수신이 여기서 레인 하나로 직렬화되므로 봉투 까기 말고는 두지 않는다.
    OnRecvStream = 0x10000,

    // ── LB -> BASIC ───────────────────────────────────────────────────────────
    // owner = playerId. 봉투를 깐 뒤라 여기서 비로소 접속자 수만큼 갈라진다.
    FromWorldStream,

    // ── LB -> TICK ────────────────────────────────────────────────────────────
    // owner = 그 존의 틱 주인. 쌓았다가 다음 틱 시야 갱신 때 반영한다: 격자를 쓰는 곳을 TICK 하나로 둔다.
    GhostSync,

    // ── TICK -> BASIC ─────────────────────────────────────────────────────────
    // owner = 처치자 playerId. 지갑·가방은 그 사람 BASIC 전용 모델이라 TICK 이 직접 넣지 않고 넘긴다(줍기와 같은 레인·같은 UoW 길).
    KillLoot,

    // ── TIMER -> TICK ─────────────────────────────────────────────────────────
    // owner = 그 존의 틱 주인.
    ZoneTick,

    // ── BASIC/TICK -> BROADCAST ───────────────────────────────────────────────
    // owner = zoneId: 같은 존의 편지는 보낸 순서대로 나가야 한다(채팅 두 줄이 뒤바뀌면 눈에 띈다).
    Fanout,

    // owner = zoneId. TIMER 레인을 거치는 이유: 타이머 콜백(스레드풀)에서 바로 비우면 함을 두 스레드가 만진다.
    FanoutFlush,

    // ── TIMER 레인 ────────────────────────────────────────────────────────────
    // owner = 고정 상수(만기에는 주인이 없다).
    TimerTick,
    TimerFanoutFlush,
    TimerStatsDump,  // 지금 보내는 곳이 없다(10초 통계는 ZoneApp 의 RepeatingTimer 가 직접 찍는다)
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

// BASIC 은 봉투를 모른다. playerId 가 곧 주인이라 봉투에 실려 와야 LB 가 누구 것인지 안다.
struct FromWorldStreamBody final
{
    PacketId packetId{};
    Core::SessionId clientSessionId{};
    Common::PlayerId playerId{};
    std::vector<byte> payload;

    // 이동 예산은 이 시각으로 잰다: BASIC 이 꺼낸 시각으로 재면 레인이 밀린 만큼이 정상 사용자의 TooFast 가 된다.
    std::chrono::steady_clock::time_point receivedAt{};
};

// 룻은 바닥에 이미 있다(못 넣으면 그대로 남는다). BASIC 은 지금 이 존의 그 id 객체가 killer 일 때만 넣는다:
// 나갔다 다시 들어온 새 접속은 받지 않는다.
struct KillLootBody final
{
    Common::PlayerId playerId{};
    Player::WPtr killer;
    std::vector<Common::UnitId> loots;   // 설정(loot.kill_grant)으로 빠졌으면 빈다
    int32_t exp{};
};

struct TimerTickBody final
{
    // 박자 시각(RepeatingTimer::DueAt). 스레드풀 콜백 지연까지 재려고 싣는다.
    std::chrono::steady_clock::time_point dueAt{};
};

// 존마다 하나(TimerProcessor 가 소유). 틱이 큐에 있는 동안 온 박자는 넣지 않고 세기만 한다: 틱이 박자보다 오래 걸려도
// TICK 큐에 틱이 쌓이지 않게(쌓이면 밀린 틱을 다 돌 때까지 다른 존 메시지도 늦고 큐가 끝없이 자란다).
struct ZoneTickGate final
{
    std::atomic<bool> queued{false};
    std::atomic<int64_t> mergedBeats{0};
};

struct ZoneTickBody final
{
    float deltaSeconds{};
    int64_t nowUt{};
    // 박자 시각(TimerTickBody::dueAt): 부하 지표 LagMs 에 스레드풀 콜백 지연 + TIMER·TICK 레인 대기가 다 들어가게. 비어 있으면 재지 않는다(테스트).
    std::chrono::steady_clock::time_point scheduledAt{};
    // 없으면(테스트가 직접 넣은 틱) 합치지 않는다.
    ZoneTickGate* gate{};
};

// 대상 목록은 보내는 쪽이 걸러낸 사본이다: BROADCAST 레인이 존의 컨테이너 잠금에 묶이지 않게.
struct FanoutBody final
{
    std::vector<ClientRoute> targets;
    PacketId innerPacketId{};
    std::vector<byte> payload;
};
