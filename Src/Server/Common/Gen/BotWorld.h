// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/bot-world.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "Server/Common/Gen/Character.h"
#include "Server/Common/Gen/ClientWorld.h"
#include "Server/Common/Gen/ClientZone.h"
#include "Server/Common/Gen/Ids.h"
#include "Server/Common/Gen/Packet.h"
#include "Server/Core/Src/Packet/ByteReader.h"
#include "Server/Core/Src/Packet/ByteWriter.h"
#include "Server/Core/Src/Packet/PacketVisit.h"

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
        BotToken token{};
        SkillId attackSkill{};
        std::vector<Position> waypoints{};

        SERIALIZE_FIELDS(playerId, playerName, characterClass, token, attackSkill, waypoints)
    };

    // 이 계정 이름은 개발 봇이고 그 봇은 이 값으로 자기를 보인다(bot.cfg dev_bots.prefix + 번호, 값은 BotServer 가 계정마다 만든 OS 난수).
    // World 는 이 링크로 받은 것만 기억하고, 그 이름의 로그인이 끝날 때 같은 접속이 C2WDevBotProof 로 같은 값을 보였을 때만
    // 개발 봇(EBotKind::Dev)으로 표시한다 -- 사람이 그 이름의 계정을 먼저 만들어도 값을 모르니 봇으로 보이지 않는다. 링크가 끊기면 다 잊는다.
    struct B2WDevBotRegister
    {
        static constexpr PacketId kPacketId = PacketId::B2WDevBotRegister;

        std::string playerName{};
        BotToken token{};

        SERIALIZE_FIELDS(playerName, token)
    };

    // 개발 봇 이름(B2WDevBotRegister)을 다 보냈다. 같은 링크로 이름 뒤에 가므로 World 는 이것을 받을 때 앞 이름을 이미 기억했다.
    struct B2WDevBotRegisterDone
    {
        static constexpr PacketId kPacketId = PacketId::B2WDevBotRegisterDone;
        static constexpr size_t kWireBytes = 4;   // 와이어 고정 크기(생성기 계산)

        uint32_t count{};

        SERIALIZE_FIELDS(count)
    };

    // B2WDevBotRegisterDone 의 답. BotServer 는 이것을 받은 뒤에 개발 봇을 Gateway 로 붙인다:
    // 이름 알림(이 링크)과 로그인(Gateway 를 거치는 길)은 순서가 보장되지 않아, 시간을 기다리는 것으로는 로그인이 알림을 앞지를 수 있다.
    struct W2BDevBotRegistered
    {
        static constexpr PacketId kPacketId = PacketId::W2BDevBotRegistered;
        static constexpr size_t kWireBytes = 4;   // 와이어 고정 크기(생성기 계산)

        uint32_t count{};

        SERIALIZE_FIELDS(count)
    };

    // Shared/Schema/bot-world.yml 패킷 하나를 풀어 visitor(패킷&)로 부른다. visitor 가 받지 않는 패킷·이 파일에 없는 id 는 NotHandled, 풀기 실패는 Malformed.
    template <typename TVisitor>
    [[nodiscard]] Core::EPacketVisit VisitBotWorldPacket(const PacketId id, const std::span<const std::byte> payload, TVisitor&& visitor)
    {
        switch (id)
        {
        case PacketId::W2BOfflineStart: return Core::VisitPacketAs<W2BOfflineStart>(payload, visitor);
        case PacketId::B2WDevBotRegister: return Core::VisitPacketAs<B2WDevBotRegister>(payload, visitor);
        case PacketId::B2WDevBotRegisterDone: return Core::VisitPacketAs<B2WDevBotRegisterDone>(payload, visitor);
        case PacketId::W2BDevBotRegistered: return Core::VisitPacketAs<W2BDevBotRegistered>(payload, visitor);
        default: return Core::EPacketVisit::NotHandled;
        }
    }
}
