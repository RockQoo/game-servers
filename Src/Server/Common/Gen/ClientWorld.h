// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/client-world.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "Server/Common/Gen/Character.h"
#include "Server/Common/Gen/Error.h"
#include "Server/Common/Gen/Info.h"
#include "Server/Common/Gen/Packet.h"
#include "Server/Core/Src/Packet/ByteReader.h"
#include "Server/Core/Src/Packet/ByteWriter.h"

namespace Common
{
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
}
