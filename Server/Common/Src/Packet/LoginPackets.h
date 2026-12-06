#pragma once

#include "Server/Common/Src/CharacterClass.h"
#include "Server/Common/Src/ContentLimit.h"
#include "Server/Common/Src/ErrorCode.h"
#include "Server/Common/Src/Ids.h"
#include "Server/Common/Src/LevelInfo.h"
#include "Server/Common/Src/PacketId.h"

#include "Server/Core/Src/Packet/ByteReader.h"
#include "Server/Core/Src/Packet/ByteWriter.h"

namespace Common
{
    // 로그인 요청. **World 가 끝점인 유일한 대역(C2W)** 이라 존으로 넘어가지 않는다.
    // 계정이 없으면 서버가 그 자리에서 만든다(Sql/players.sql 의 usp_players_upsert).
    //
    // characterClass 는 **새로 만들 때만** 쓴다. 이미 있는 계정이면 무엇을 보내든 그 계정의 직업으로 들어간다.
    // 없는 계정인데 None 이면 아무것도 만들지 않고 LoginClassRequired 로 답한다 -- 클라이언트가 직업 선택 화면을 띄워
    // 같은 이름·비밀번호에 직업을 붙여 다시 보낸다. 처음부터 직업을 실어 보내면(부하 봇) 한 번에 만들어진다.
    struct C2WLogin
    {
        static constexpr PacketId kPacketId = PacketId::C2WLogin;

        std::string playerName;
        std::string password;
        ECharacterClass characterClass{};

        // 이름의 길이·UTF-8, 비밀번호 길이, 모르는 직업은 핸들러가 보고 LoginInvalidInput 으로 답한다(LoginProcessor::HandleLogin).
        SERIALIZE_FIELDS(playerName, password, characterClass)
    };

    // 로그인 결과. **이름만으로 결과임이 분명해 Result 접미사를 안 붙였다**.
    struct W2CLogin
    {
        static constexpr PacketId kPacketId = PacketId::W2CLogin;

        EErrorCode errorCode{};
        int64_t playerId{};
        std::string playerName;
        ECharacterClass characterClass{};   // 그 계정의 직업(DB players.class_id). 클라이언트가 HP·기본 공격·모델을 고른다
        LevelInfo level;                    // 그 계정의 레벨·경험치(DB players.level·exp). 실패면 기본값(1, 0)

        // 받는 쪽은 서버가 아니라 클라이언트다. 실패면 playerId 는 0 이고 이름이 비고 직업은 None 으로 온다 -- errorCode 로만 판정할 것.
        // errorCode 는 밑바탕이 int32 라 4바이트로 실린다.
        SERIALIZE_FIELDS(errorCode, playerId, playerName, characterClass, level)
    };

    // 클라이언트가 붙었다/끊겼다. **보내는 건 GatewayServer 프로세스**라 C2W 가 아니라 G2W 다
    // (접두사는 "실제로 소켓에 쓰는 프로세스" 기준이다). 누구인지는 G2WRelay 봉투의 clientSessionId 가 말하므로
    // 본문이 없다.
    struct G2WClientConnected
    {
        static constexpr PacketId kPacketId = PacketId::G2WClientConnected;

        SERIALIZE_FIELDS()
    };

    struct G2WClientDisconnected
    {
        static constexpr PacketId kPacketId = PacketId::G2WClientDisconnected;

        SERIALIZE_FIELDS()
    };
}
