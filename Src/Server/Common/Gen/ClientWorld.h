// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/client-world.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "Server/Common/Gen/Character.h"
#include "Server/Common/Gen/ClientZone.h"
#include "Server/Common/Gen/Error.h"
#include "Server/Common/Gen/Ids.h"
#include "Server/Common/Gen/Info.h"
#include "Server/Common/Gen/Packet.h"
#include "Server/Core/Src/Packet/ByteReader.h"
#include "Server/Core/Src/Packet/ByteWriter.h"
#include "Server/Core/Src/Packet/PacketVisit.h"

namespace Common
{
    // 서버 봇임을 보이는 128비트 난수(OS 난수). 클라이언트는 모르고 World 와 BotServer 만 서버 연결로 주고받는다.
    // 오프라인 봇: World 가 오프라인 시작 때 만들어 BotServer 에만 주고(W2BOfflineStart) 봇이 로그인할 때 돌려준다(1회용,
    // world.cfg offline.ticket_ttl_ms 가 지나면 받지 않는다). 개발 봇: BotServer 가 계정마다 만들어 이름과 함께 알리고(B2WDevBotRegister)
    // 봇이 로그인 앞에 C2WDevBotProof 로 보인다.
    struct BotToken
    {
        static constexpr size_t kWireBytes = 16;   // 와이어 고정 크기(생성기 계산)

        uint64_t high{};
        uint64_t low{};

        SERIALIZE_FIELDS(high, low)
    };

    // 로그인 요청. **World 가 끝점인 유일한 대역(C2W)** 이라 존으로 넘어가지 않는다.
    // 계정이 없으면 서버가 그 자리에서 만든다(Src/Server/Sql/players.sql 의 usp_players_upsert).
    //
    // characterClass 는 **새로 만들 때만** 쓴다. 이미 있는 계정이면 무엇을 보내든 그 계정의 직업으로 들어간다.
    // 없는 계정인데 None 이면 아무것도 만들지 않고 LoginClassRequired 로 답한다 -- 클라이언트가 직업 선택 화면을 띄워
    // 같은 이름·비밀번호에 직업을 붙여 다시 보낸다. 처음부터 직업을 실어 보내면(부하 봇) 한 번에 만들어진다.
    // 이름의 길이·UTF-8, 비밀번호 길이, 모르는 직업은 핸들러가 보고 LoginInvalidInput 으로 답한다(LoginProcessor::HandleLogin).
    struct C2WLogin
    {
        static constexpr PacketId kPacketId = PacketId::C2WLogin;

        std::string playerName{};
        std::string password{};
        ECharacterClass characterClass{};

        SERIALIZE_FIELDS(playerName, password, characterClass)
    };

    // 로그인 결과. **이름만으로 결과임이 분명해 Result 접미사를 안 붙였다**.
    // 받는 쪽은 서버가 아니라 클라이언트다. 실패면 playerId 는 0 이고 이름이 비고 직업은 None 으로 온다 -- errorCode 로만 판정할 것.
    // errorCode 는 밑바탕이 int32 라 4바이트로 실린다.
    struct W2CLogin
    {
        static constexpr PacketId kPacketId = PacketId::W2CLogin;

        EErrorCode errorCode{};
        int64_t playerId{};
        std::string playerName{};
        // 그 계정의 직업(DB players.class_id). 클라이언트가 HP·기본 공격·모델을 고른다
        ECharacterClass characterClass{};
        // 그 계정의 레벨·경험치(DB players.level·exp). 실패면 기본값(1, 0)
        LevelInfo level{};

        SERIALIZE_FIELDS(errorCode, playerId, playerName, characterClass, level)
    };

    // 살아 있다는 알림. 본문도 응답도 없다 -- World 가 받은 시각만 갱신한다(BasicProcessor::HandleFromClient).
    // 클라이언트·봇은 로비(로그인 전·직업 선택)에서 3초, 존 안에서 5초마다 보낸다(Net/PingTimer.cs). 접속 뒤(로그인 전 포함,
    // 로그인 DB 왕복 중 제외) world.cfg keepalive.timeout_ms(기본 13초) 동안 이것을 포함해 클라이언트 패킷이 하나도 없으면
    // World 가 Gateway 에 끊기를 지시한다. 로그인 전은 접속 시각부터 센다.
    // 왕복 시간은 따로 재지 않는다 -- 존 안에서는 C2ZEcho 가 그 일을 한다.
    struct C2WPing
    {
        static constexpr PacketId kPacketId = PacketId::C2WPing;
        static constexpr size_t kWireBytes = 0;   // 와이어 고정 크기(생성기 계산)

        SERIALIZE_FIELDS()
    };

    // 오프라인 모드 시작. 존 안에 들어와 있는 사람만 보낼 수 있고, 결과는 W2COfflineStart 다.
    // 성공하면 클라이언트는 연결을 닫는다 -- 같은 계정 규칙이 남은 접속을 끊고 봇이 다시 시도해 들어온다(Docs/offline-mode.html).
    // 경로 개수(1~상한)·좌표(유한, 어느 존 안)와 기술 번호(0 아님)는 World 가 본다. 기술을 실제로 쓸 수 있는지는 존이 공격 때 본다(UnknownSkill).
    struct C2WOfflineStart
    {
        static constexpr PacketId kPacketId = PacketId::C2WOfflineStart;
        // 경로 지점 상한. 봇은 이 순서대로 돌고 끝에서 처음으로 돌아간다
        static constexpr size_t kMaxWaypoints = 32;

        std::vector<Position> waypoints{};
        // 그 직업의 기술(클라이언트는 기본 공격 첫 단계를 싣는다). 봇은 직업 기술(basic_skills + skills)을 섞어 쓰고 이 값은 직업 표를 모를 때만 쓴다
        SkillId attackSkill{};

        SERIALIZE_FIELDS(waypoints, attackSkill)
    };

    // C2WOfflineStart 의 결과. 성공(0)이 아니면 아무 일도 일어나지 않았다(접속은 그대로).
    struct W2COfflineStart
    {
        static constexpr PacketId kPacketId = PacketId::W2COfflineStart;
        static constexpr size_t kWireBytes = 4;   // 와이어 고정 크기(생성기 계산)

        EErrorCode errorCode{};

        SERIALIZE_FIELDS(errorCode)
    };

    // 개발 봇의 증명(BotServer 의 개발 봇만 보낸다). 로그인(C2WLogin) 앞에 같은 접속으로 보내고, World 는 로그인이 끝날 때 그 계정 이름으로
    // BotServer 가 알린 값과 맞으면 개발 봇으로 표시한다. 틀리거나 없으면 사람이다(로그인 자체는 비밀번호로 한다). 응답은 없다.
    struct C2WDevBotProof
    {
        static constexpr PacketId kPacketId = PacketId::C2WDevBotProof;
        static constexpr size_t kWireBytes = 16;   // 와이어 고정 크기(생성기 계산)

        BotToken token{};

        SERIALIZE_FIELDS(token)
    };

    // 오프라인 봇의 로그인(BotServer 가 Gateway 로 보낸다). playerId 는 누구의 토큰과 대조할지 고르는 데만 쓴다 -- 토큰 없이 playerId 만으로는
    // 절대 들어올 수 없다. 결과는 C2WLogin 과 같은 W2CLogin 이고, 같은 계정의 앞선 접속이 남아 있으면 306 이 와서 다시 보낸다.
    struct C2WOfflineLogin
    {
        static constexpr PacketId kPacketId = PacketId::C2WOfflineLogin;
        static constexpr size_t kWireBytes = 24;   // 와이어 고정 크기(생성기 계산)

        int64_t playerId{};
        BotToken token{};

        SERIALIZE_FIELDS(playerId, token)
    };

    // Shared/Schema/client-world.yml 패킷 하나를 풀어 visitor(패킷&)로 부른다. visitor 가 받지 않는 패킷·이 파일에 없는 id 는 NotHandled, 풀기 실패는 Malformed.
    template <typename TVisitor>
    [[nodiscard]] Core::EPacketVisit VisitClientWorldPacket(const PacketId id, const std::span<const std::byte> payload, TVisitor&& visitor)
    {
        switch (id)
        {
        case PacketId::C2WLogin: return Core::VisitPacketAs<C2WLogin>(payload, visitor);
        case PacketId::W2CLogin: return Core::VisitPacketAs<W2CLogin>(payload, visitor);
        case PacketId::C2WPing: return Core::VisitPacketAs<C2WPing>(payload, visitor);
        case PacketId::C2WOfflineStart: return Core::VisitPacketAs<C2WOfflineStart>(payload, visitor);
        case PacketId::W2COfflineStart: return Core::VisitPacketAs<W2COfflineStart>(payload, visitor);
        case PacketId::C2WDevBotProof: return Core::VisitPacketAs<C2WDevBotProof>(payload, visitor);
        case PacketId::C2WOfflineLogin: return Core::VisitPacketAs<C2WOfflineLogin>(payload, visitor);
        default: return Core::EPacketVisit::NotHandled;
        }
    }
}
