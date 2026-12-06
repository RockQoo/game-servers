// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/packet.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
#pragma once

#include <cstdint>
#include <string_view>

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
        // 시야에 들어온 유닛 목록(id, 종류, 모양, 좌표, HP, 최대 HP, 레벨 -- 유닛마다 27바이트). 입장 직후엔 둘레 전원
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

        // ---- C2W (2000 ~ 2999) ----
        // 클라이언트 -> World. **이 대역만 World 가 끝점이다.** Gateway 는 여전히 내용을 모르는 릴레이지만, World 는
        // 봉투 안의 id 가 이 대역이면 존으로 넘기지 않고 직접 처리한다(BasicProcessor::HandleFromClient -> LoginProcessor)
        // playerName + password(둘 다 길이 접두). 계정이 없으면 그 자리에서 만든다
        C2WLogin = 2001,

        // ---- W2C (3000 ~ 3999) ----
        // World -> 클라이언트
        // C2WLogin 의 결과. errorCode(4) + playerId(8) + playerName(길이 접두) + 직업(1) + LevelInfo(레벨 1 + 경험치 4).
        // 실패면 playerId=0 + 빈 이름 + 직업 None + 레벨 1·경험치 0. 성공이면 곧이어 존 입장이 진행된다
        W2CLogin = 3002,

        // ---- G2W (4000 ~ 4999) ----
        // Gateway -> World
        // 클라이언트 accept 직후. G2WRelay 봉투 안에 실린다(본문 없음)
        G2WClientConnected = 4001,
        // 클라이언트 접속 종료. G2WRelay 봉투 안에 실린다(본문 없음)
        G2WClientDisconnected = 4002,
        // RelayEnvelope + 안쪽 패킷(클라이언트 원본 또는 위 접속 알림)
        G2WRelay = 4003,

        // ---- W2G (5000 ~ 5999) ----
        // World -> Gateway
        // RelayEnvelope + 클라이언트에게 보낼 원본 패킷 그대로
        W2GRelay = 5001,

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

        // 예약(쓰지 않는 값, 재사용 금지): 1005, 1006, 3001, 7006
    };

    // PacketId → 이름(로그·지표용). 모르는 값은 빈 문자열.
    [[nodiscard]] constexpr std::string_view PacketIdName(const PacketId value) noexcept
    {
        switch (value)
        {
        case PacketId::C2ZEcho: return "C2ZEcho";
        case PacketId::C2ZChat: return "C2ZChat";
        case PacketId::C2ZMove: return "C2ZMove";
        case PacketId::C2ZMailAdd: return "C2ZMailAdd";
        case PacketId::C2ZMailDel: return "C2ZMailDel";
        case PacketId::C2ZMailBuy: return "C2ZMailBuy";
        case PacketId::C2ZAttack: return "C2ZAttack";
        case PacketId::C2ZPickup: return "C2ZPickup";
        case PacketId::Z2CEcho: return "Z2CEcho";
        case PacketId::Z2CChatNotify: return "Z2CChatNotify";
        case PacketId::Z2CMoveNotify: return "Z2CMoveNotify";
        case PacketId::Z2CEnterZoneNotify: return "Z2CEnterZoneNotify";
        case PacketId::Z2CTaskResult: return "Z2CTaskResult";
        case PacketId::Z2CUnitAppear: return "Z2CUnitAppear";
        case PacketId::Z2CUnitDisappear: return "Z2CUnitDisappear";
        case PacketId::Z2CAttackNotify: return "Z2CAttackNotify";
        case PacketId::Z2CAttackRejected: return "Z2CAttackRejected";
        case PacketId::Z2CRespawnNotify: return "Z2CRespawnNotify";
        case PacketId::Z2CPlayerSnapshot: return "Z2CPlayerSnapshot";
        case PacketId::Z2CSkillNotify: return "Z2CSkillNotify";
        case PacketId::Z2CLevelUpNotify: return "Z2CLevelUpNotify";
        case PacketId::C2WLogin: return "C2WLogin";
        case PacketId::W2CLogin: return "W2CLogin";
        case PacketId::G2WClientConnected: return "G2WClientConnected";
        case PacketId::G2WClientDisconnected: return "G2WClientDisconnected";
        case PacketId::G2WRelay: return "G2WRelay";
        case PacketId::W2GRelay: return "W2GRelay";
        case PacketId::W2ZEnterZone: return "W2ZEnterZone";
        case PacketId::W2ZLeaveZone: return "W2ZLeaveZone";
        case PacketId::W2ZRelay: return "W2ZRelay";
        case PacketId::W2ZPlayerStream: return "W2ZPlayerStream";
        case PacketId::W2ZGhostSync: return "W2ZGhostSync";
        case PacketId::Z2WZoneRegister: return "Z2WZoneRegister";
        case PacketId::Z2WRelay: return "Z2WRelay";
        case PacketId::Z2WZoneTransfer: return "Z2WZoneTransfer";
        case PacketId::Z2WUnitOfWorkStream: return "Z2WUnitOfWorkStream";
        case PacketId::Z2WLeaveZoneDone: return "Z2WLeaveZoneDone";
        case PacketId::Z2WPlayerStream: return "Z2WPlayerStream";
        case PacketId::Z2WGhostSync: return "Z2WGhostSync";
        }
        return {};
    }
}

// `Common::` 없이 바로 쓰기 위한 전역 노출. enum class 라 열거자는 여전히 타입 이름으로 한정한다.
using Common::PacketId;
