// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/packet.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
#pragma once

#include <cstdint>

namespace Common
{
    // Core::PacketHeader::id 에 실리는 애플리케이션 수준 패킷 타입 id 전체.
    //
    // 이름 앞 3글자는 예외 없이 "보내는 노드 2 받는 노드"다(C=클라, W=World, G=Gateway, Z=Zone). 기준은 논리적 주체가 아니라
    // **실제로 그 패킷을 소켓에 쓰는 프로세스**다 -- G2WClientConnected 는 클라이언트 접속을 알리는 내용이지만 보내는 건
    // GatewayServer 프로세스이므로 C2W 가 아니라 G2W 다.
    //
    // 방향마다 1000 단위로 대역을 잘라 쓴다. Header 에는 id 하나뿐이라 헤더만 봐서는 어느 링크에서 온 값인지 알 수 없는데,
    // 대역이 겹치지 않으면 값 하나로 판정된다 -- 잘못 흘러든 패킷이 다른 뜻으로 조용히 해석되는 대신 미등록 id 로 즉시 튕긴다.
    // 대역 안에서는 "대역 시작 + 1"부터 세고, 지운 패킷의 번호는 재사용하지 않는다(reserved).
    // C# 에는 클라이언트가 보거나 보내는 대역(C2Z·Z2C·C2W·W2C)만 만든다. 서버 내부 링크 대역은 Gateway 가 벗겨서 넘긴다.
    enum class PacketId : uint16_t
    {
        // ---- C2Z (1 ~ 999) ----
        // 클라이언트 -> Zone
        // 상태 확인용. 공유 상태가 없어 Zone 의 LB 스레드가 즉시 되돌려준다
        C2ZEcho = 1,
        // 길이 접두 문자열
        C2ZChat = 2,
        // Position. 존 BASIC 레인이 요청만 기록하고 TICK 이 확정한다
        C2ZMove = 3,
        // title/body/durationSec, Core::UnitOfWork 경유
        C2ZMailAdd = 4,
        // mailId, Core::UnitOfWork 경유
        C2ZMailDel = 5,
        // title/body/durationSec/price. 우편 지급 + 골드 차감을 한 트랜잭션으로 처리한다
        // -- 뒤(골드)에서 실패하면 앞(우편)이 역순으로 되돌아간다
        C2ZMailBuy = 6,
        // 대상 unitId + 기술 번호(skills.csv id). 사거리·쿨다운·생존은 서버가 판정한다
        C2ZAttack = 7,
        // 룻 unitId. 거리·먼저 주운 사람은 서버가 판정하고 결과는 Z2CTaskResult(재화·아이템 태스크)
        C2ZPickup = 8,
        // 봇이 지금 하는 일(EBotState). World 가 봇으로 표시한 접속(EBotKind)만 존이 받는다
        C2ZBotState = 9,
        // 상점 NPC 에게서 사기(npcId, 아이템 번호, 개수). 결과는 Z2CTaskResult + Z2CNpcShopBuyResult
        C2ZNpcShopBuy = 10,
        // 가방의 묶음 팔기(itemId, 개수). 결과는 Z2CTaskResult + Z2CNpcShopSellResult
        C2ZNpcShopSell = 11,
        // 물약 먹기(itemId). 결과는 Z2CTaskResult + Z2CItemUseResult
        C2ZItemUse = 12,
        // 회피 이동(구르기·점멸) 도착 좌표. 서버가 거리·쿨다운을 보고 받으면 잠깐 무적, 거절이면 Z2CMoveCorrect
        C2ZDodge = 13,

        // ---- Z2C (1000 ~ 1999) ----
        // Zone -> 클라이언트
        // C2ZEcho 의 응답. 본문은 받은 것 그대로
        Z2CEcho = 1001,
        // sessionId + 메시지. 존 내부 브로드캐스트
        Z2CChatNotify = 1002,
        // [unitId + Position] 목록. 존 틱마다 받는 사람별로 시야 안 이동을 한 통에
        Z2CMoveNotify = 1003,
        // 존 배정(신규 입장 또는 핸드오프 전입) 통지
        Z2CEnterZoneNotify = 1004,
        // errorCode(4) + requestPacketId(2) + UnitOfWork 태스크 스트림. 성공하면 클라이언트가 그 태스크를 자기 메모리에 그대로
        // 적용해 서버와 동기화하고, 실패하면 스트림 없이 에러만 온다. requestPacketId=0 은 요청 없이 서버가 만든 변경(메일 만료 등)
        Z2CTaskResult = 1007,
        // 시야에 들어온 유닛 목록(id, 종류, 모양, 좌표, HP, 최대 HP, 레벨, 봇 종류·상태 -- 유닛마다 29바이트). 입장 직후엔 둘레 전원
        Z2CUnitAppear = 1008,
        // 시야에서 빠진 유닛 id 목록
        Z2CUnitDisappear = 1009,
        // 공격자, 대상, 기술, 피해, 남은 HP. 대상 둘레 + 때린 플레이어 본인(목록에 없으면 더함, 한 통)에 보낸다(HP 0 = 죽음)
        Z2CAttackNotify = 1010,
        // 공격 거절 이유. 공격한 사람에게만
        Z2CAttackRejected = 1011,
        // 부활(좌표, HP). 부활한 유닛 둘레에 보낸다
        Z2CRespawnNotify = 1012,
        // 입장 때 내 재화·가방·우편(최신부터, 프레임에 맞게 자름). 그 뒤 변경은 Z2CTaskResult
        Z2CPlayerSnapshot = 1013,
        // 시전 시작·취소, 투사체 출발(결과보다 먼저). 시전자 둘레 Near + 경계 너머 고스트 둘레
        Z2CSkillNotify = 1014,
        // 레벨이 올랐다(unitId, 레벨, HP, 최대 HP). 오른 사람 둘레 Near + Far + 경계 너머 고스트 둘레
        Z2CLevelUpNotify = 1015,
        // 이동이 거절됐다(서버 좌표 + 이유). 거절된 사람에게만. 받으면 내 캐릭터를 그 자리로 바로 옮긴다
        Z2CMoveCorrect = 1016,
        // 봇의 상태가 바뀌었다(unitId, 봇 종류, 상태). 그 봇 둘레 Near + Far + 경계 너머 고스트 둘레. 머리 위 "[오프라인] 사냥 중"
        Z2CBotStateNotify = 1017,
        // 전투 밖의 HP 변화(자연 회복·물약). 그 사람 둘레 Near(본인 포함)
        Z2CHpNotify = 1018,
        // 내 MP(입장·기술·회복·물약·레벨 업 뒤). 본인에게만
        Z2CMpNotify = 1019,
        // 사기 결말(오류 코드). 산 사람에게만
        Z2CNpcShopBuyResult = 1020,
        // 팔기 결말(오류 코드, 받은 골드). 판 사람에게만
        Z2CNpcShopSellResult = 1021,
        // 물약 먹기 결말(오류 코드). 먹은 사람에게만
        Z2CItemUseResult = 1022,

        // ---- C2W (2000 ~ 2999) ----
        // 클라이언트 -> World. **이 대역만 World 가 끝점이다.** Gateway 는 여전히 내용을 모르는 릴레이지만, World 는
        // 봉투 안의 id 가 이 대역이면 존으로 넘기지 않고 직접 처리한다(BasicProcessor::HandleFromClient -> LoginProcessor)
        // playerName + password(둘 다 길이 접두). 계정이 없으면 그 자리에서 만든다
        C2WLogin = 2001,
        // 살아 있다는 알림(본문 없음, 응답 없음). 로비 3초·존 안 5초마다 보낸다. World 는 받은 시각만 갱신한다 --
        // 접속 뒤(로그인 전 포함, 로그인 DB 왕복 중 제외) world.cfg keepalive.timeout_ms 동안 클라이언트 패킷이 하나도 없으면
        // Gateway 에 끊기를 지시한다
        C2WPing = 2002,
        // 오프라인 모드 시작 요청(경로 지점 목록 + 쓸 기술). 존 안의 사람만. 결과는 W2COfflineStart
        C2WOfflineStart = 2003,
        // 오프라인 봇의 로그인(playerId + 일회용 토큰). BotServer 의 봇만 보낸다 -- 토큰이 없으면 들어올 수 없다
        C2WOfflineLogin = 2004,
        // 개발 봇의 증명(BotServer 가 알린 그 계정의 값). 로그인 앞에 보낸다. 없거나 틀리면 개발 봇 표시만 없다
        C2WDevBotProof = 2005,

        // ---- W2C (3000 ~ 3999) ----
        // World -> 클라이언트
        // C2WLogin 의 결과. errorCode(4) + playerId(8) + playerName(길이 접두) + 직업(1) + LevelInfo(레벨 1 + 경험치 4).
        // 실패면 playerId=0 + 빈 이름 + 직업 None + 레벨 1·경험치 0. 성공이면 곧이어 존 입장이 진행된다
        W2CLogin = 3002,
        // C2WOfflineStart 의 결과(errorCode). 성공이면 클라이언트는 연결을 닫고 봇이 그 캐릭터로 들어온다
        W2COfflineStart = 3003,

        // ---- G2W (4000 ~ 4999) ----
        // Gateway -> World
        // 클라이언트 accept 직후. 앞 8바이트 세션ID 뒤 패킷 데이터 없음
        G2WClientConnected = 4001,
        // 클라이언트 접속 종료. 앞 8바이트 세션ID 뒤 패킷 데이터 없음
        G2WClientDisconnected = 4002,

        // ---- W2G (5000 ~ 5999) ----
        // World -> Gateway
        // RelayEnvelope + 클라이언트에게 보낼 원본 패킷 그대로
        W2GRelay = 5001,
        // 그 클라이언트 연결을 끊어라(clientSessionId). World 가 시간 초과(world.cfg keepalive.timeout_ms)로 판단해 보낸다.
        // Gateway 는 소켓만 닫고, 정리는 평소 끊김 길(G2WClientDisconnected)을 탄다
        W2GDisconnectClient = 5002,
        // Z2WClientBundle 의 묶음을 그대로(머리의 gatewayLinkId 만 뺌). 클라이언트별 원본 패킷 여러 개(RelayEnvelope.h)
        W2GClientBundle = 5003,

        // ---- W2Z (6000 ~ 6999) ----
        // World -> Zone
        // 플레이어를 이 존에 입장(신규 배정 또는 핸드오프 전입)시킴. W2ZPlayerStream 안
        W2ZEnterZone = 6001,
        // 접속 종료로 이 존에서 플레이어를 제거하라는 지시. W2ZPlayerStream 안
        W2ZLeaveZone = 6002,
        // RelayEnvelope + 클라이언트 원본 패킷 그대로
        W2ZRelay = 6003,
        // PlayerStreamEnvelope + 안쪽 패킷(클라이언트 원본 C2Z 또는 위 W2Z).
        // W2ZRelay 와 달리 playerId 가 봉투에 실린다
        W2ZPlayerStream = 6004,
        // 옆 존 경계 띠의 유닛 상태와 전투 통지(고스트). 받을 존 근처 것만 골라 넘긴다
        W2ZGhostSync = 6005,

        // ---- Z2W (7000 ~ 7999) ----
        // Zone -> World
        // Zone 접속 직후, 이 Zone 이 담당하는 x구간을 알림
        Z2WZoneRegister = 7001,
        // RelayEnvelope + 클라이언트에게 보낼 원본 패킷 그대로
        Z2WRelay = 7002,
        // 존 경계를 넘는 이동. Zone 이 로컬 상태를 먼저 지우고 요청한다. Z2WPlayerStream 안
        Z2WZoneTransfer = 7003,
        // Mail 등 변경 이벤트 묶음(Core::UnitOfWork 가 직렬화). Z2WPlayerStream 안
        Z2WUnitOfWorkStream = 7004,
        // W2ZLeaveZone 처리 끝. 이 사람의 변경 스트림은 전부 이보다 먼저 나갔다. Z2WPlayerStream 안
        Z2WLeaveZoneDone = 7005,
        // PlayerStreamEnvelope + 안쪽 패킷(위 Z2W, 또는 존 이동이 시작돼 처리하지 못하고 되돌린 클라이언트 원본 C2Z
        // -- World 가 지금 존으로 다시 넣는다)
        Z2WPlayerStream = 7007,
        // 이 존 경계 띠의 유닛 상태와 전투 통지. 틱마다 한 벌(고스트, ZoneLinkPackets.h)
        Z2WGhostSync = 7008,
        // Gateway 하나에 갈 클라이언트행 원본 패킷 묶음(BROADCAST 레인이 비울 때마다). World 는 풀지 않고 그 Gateway 로 넘긴다(RelayEnvelope.h)
        Z2WClientBundle = 7009,

        // ---- W2B (8000 ~ 8999) ----
        // World -> BotServer(봇 제어 링크, world.cfg ports.bot)
        // 이 캐릭터의 오프라인 봇을 띄워라(playerId, 이름, 직업, 일회용 토큰, 기술, 경로)
        W2BOfflineStart = 8001,
        // 앞서 받은 개발 봇 이름을 다 기억했다. BotServer 는 이것을 받은 뒤에 개발 봇을 붙인다
        W2BDevBotRegistered = 8002,

        // ---- B2W (9000 ~ 9999) ----
        // BotServer -> World
        // 이 계정 이름은 개발 봇이다. World 는 그 이름의 로그인을 개발 봇(EBotKind::Dev)으로 표시한다. 링크가 끊기면 잊는다
        B2WDevBotRegister = 9001,
        // 개발 봇 이름을 다 보냈다. World 는 앞 이름을 다 기억한 뒤 W2BDevBotRegistered 로 답한다
        B2WDevBotRegisterDone = 9002,

        // 예약(쓰지 않는 값, 재사용 금지): 1005, 1006, 3001, 4003, 7006
    };
}

// `Common::` 없이 바로 쓰기 위한 전역 노출. enum class 라 열거자는 여전히 타입 이름으로 한정한다.
using Common::PacketId;
