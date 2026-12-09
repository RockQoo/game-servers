// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/bot-world.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "Server/Common/Gen/Character.h"
#include "Server/Common/Gen/ClientWorld.h"
#include "Server/Common/Gen/ClientZone.h"
#include "Server/Common/Gen/Ids.h"
#include "Server/Common/Gen/Packet.h"
#include "Server/Core/Src/Packet/ByteReader.h"
#include "Server/Core/Src/Packet/ByteWriter.h"

namespace Common
{
    // 이 캐릭터의 오프라인 봇을 띄워라. BotServer 는 Gateway 에 접속 하나를 열고 C2WOfflineLogin{playerId, token} 으로 들어간다.
    // 토큰은 이 링크로만 나간다(클라이언트는 모른다).
    struct W2BOfflineStart
    {
        static constexpr PacketId kPacketId = PacketId::W2BOfflineStart;
        // 로그인이 받는 이름(글자 수 상한 32 x UTF-8 3바이트)이 다 들어간다(WorldConfig.h static_assert)
        static constexpr size_t kMaxPlayerNameBytes = 96;

        int64_t playerId{};
        std::string playerName{};
        ECharacterClass characterClass{};
        OfflineToken token{};
        SkillId attackSkill{};
        std::vector<Position> waypoints{};

        SERIALIZE_FIELDS(playerId, playerName, characterClass, token, attackSkill, waypoints)
    };

    // 이 계정 이름은 개발 봇이다(bot.cfg dev_bots.prefix + 번호). World 는 이 링크로 받은 이름만 기억하고, 그 이름의 로그인이 끝나면
    // 개발 봇(EBotKind::Dev)으로 표시한다 -- 클라이언트가 스스로 봇이라 주장할 길이 없다. 링크가 끊기면 다 잊는다.
    struct B2WDevBotRegister
    {
        static constexpr PacketId kPacketId = PacketId::B2WDevBotRegister;

        std::string playerName{};

        SERIALIZE_FIELDS(playerName)
    };
}
