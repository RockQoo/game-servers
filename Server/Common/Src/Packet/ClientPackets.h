#pragma once

#include "Server/Common/Src/PacketId.h"

#include "Server/Common/Src/Packet/ZonePackets.h"

#include "Server/Core/Src/Packet/ByteReader.h"
#include "Server/Core/Src/Packet/ByteWriter.h"
#include "Server/Common/Src/Combat.h"
#include "Server/Common/Src/ContentLimit.h"
#include "Server/Common/Src/Ids.h"

namespace Common
{
    // 클라이언트가 보내는 요청 하나 = 여기 구조체 하나. 이름은 패킷 id 그대로 쓴다.
    //
    // **파싱이 핸들러 안에 있지 않은 이유**: 예전에는 핸들러마다 BinaryReader를 열고
    // ReadString/Read를 늘어놓은 뒤 실패하면 InvalidPayload를 UnitOfWork에 넣었다. 그러면
    // 콘텐츠 코드 절반이 바이트 해석이고, "형식이 틀렸다"와 "내용이 틀렸다"(잔액 부족 등)가
    // 같은 자리에서 섞인다. 파싱을 디스패치 앞으로 빼면 핸들러는 이미 해석된 값만 받는다
    // -- Player/PlayerContext.h 와 Server/Core/Src/Packet/PacketDispatcher.h 참고.
    //
    // 해석은 **형식만** 본다(바이트를 읽을 수 있는가). 값의 타당성(문자열 길이·UTF-8, 음수 가격, 말이 안 되는
    // 만료 시간 등)은 콘텐츠 판단이라 핸들러가 EErrorCode로 돌려준다. 필드만 적으면 되는 것은 SERIALIZE_FIELDS 를 쓴다.

    struct C2ZMove
    {
        static constexpr PacketId kPacketId = PacketId::C2ZMove;
        Position move{};

        SERIALIZE_FIELDS(move)
    };

    struct C2ZChat
    {
        static constexpr PacketId kPacketId = PacketId::C2ZChat;
        std::string message;

        // 길이 상한·UTF-8 은 핸들러가 본다(PlayerStreamHandler::HandleChat).
        SERIALIZE_FIELDS(message)
    };

    // 우편 요청. 길이 상한·UTF-8 은 핸들러(PlayerMail)가 보고 MailTextTooLong / MailInvalidText 로 답한다.
    struct C2ZMailAdd
    {
        static constexpr PacketId kPacketId = PacketId::C2ZMailAdd;
        std::string title;
        std::string body;
        int64_t durationSec{};

        SERIALIZE_FIELDS(title, body, durationSec)
    };

    struct C2ZMailDel
    {
        static constexpr PacketId kPacketId = PacketId::C2ZMailDel;
        MailId mailId;   // int64 하나를 감싼 값이라 와이어에서도 8바이트 그대로다

        SERIALIZE_FIELDS(mailId)
    };

    struct C2ZMailBuy
    {
        static constexpr PacketId kPacketId = PacketId::C2ZMailBuy;
        std::string title;
        std::string body;
        int64_t durationSec{};
        int64_t price{};

        SERIALIZE_FIELDS(title, body, durationSec, price)
    };

    // 공격 요청. 기술 번호가 표에 있는지는 형식이 아니라 내용이라 핸들러가 본다(EAttackReject).
    struct C2ZAttack
    {
        static constexpr PacketId kPacketId = PacketId::C2ZAttack;
        UnitId target;
        ESkill skill{};

        SERIALIZE_FIELDS(target, skill)
    };

    // 왕복 확인용. 본문은 **해석하지 않는 바이트 그대로**다 -- 받은 것을 그대로 되돌려
    // 보내는 것이 이 패킷의 전부라, 문자열로 규정하지 않는다.
    struct C2ZEcho
    {
        static constexpr PacketId kPacketId = PacketId::C2ZEcho;

        std::vector<byte> data;

        void Set(const std::span<const byte> bytes) { data.assign(bytes.begin(), bytes.end()); }

        [[nodiscard]] std::vector<byte> Serialize() const { return data; }

        [[nodiscard]] bool Parse(const std::span<const byte> payload)
        {
            data.assign(payload.begin(), payload.end());
            return true;
        }
    };

    // Echo 응답. **요청과 id 를 공유하지 않는다**(한 id 는 한 방향) -- 본문은 받은 것 그대로다.
    struct Z2CEcho
    {
        static constexpr PacketId kPacketId = PacketId::Z2CEcho;

        std::vector<byte> data;

        void Set(const std::span<const byte> bytes) { data.assign(bytes.begin(), bytes.end()); }

        [[nodiscard]] std::vector<byte> Serialize() const { return data; }
    };
}
