#pragma once

#include "Server/Common/Src/PacketId.h"

#include "Server/Common/Src/Packet/ZonePackets.h"

#include "Server/Core/Src/Packet/BinaryReader.h"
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
    // Parse는 **형식만** 본다. 값의 타당성(음수 가격, 말이 안 되는 만료 시간 등)은 콘텐츠
    // 판단이라 핸들러가 EErrorCode로 돌려준다.

    struct C2ZMove
    {
        static constexpr PacketId kPacketId = PacketId::C2ZMove;
        Position move{};

        [[nodiscard]] bool Parse(const std::span<const byte> payload)
        {
            if (payload.size() < sizeof(Position))
            {
                return false;
            }
            std::memcpy(&move, payload.data(), sizeof(Position));
            return true;
        }
    };

    struct C2ZChat
    {
        static constexpr PacketId kPacketId = PacketId::C2ZChat;
        std::string message;

        [[nodiscard]] bool Parse(const std::span<const byte> payload)
        {
            Core::BinaryReader binaryReader(payload);
            if (!binaryReader.ReadString(message))
            {
                return false;
            }

            // **길이 상한은 여기서 막는다.** 채팅은 UnitOfWork를 열지 않아 에러를 돌려줄 통로가
            // 없고, 그대로 통과시키면 Z2CChatNotify가 프레임 상한을 넘어 **그 링크에 붙은 전원의
            // 연결이 끊긴다**(Server/Common/Src/ContentLimit.h 주석). 정상 클라이언트는 입력창에서 이미
            // 자르므로, 넘겨 보냈다면 조작이다.
            return message.size() <= kMaxChatBytes;
        }
    };

        // **길이 상한은 여기서 보지 않는다.** 형식은 맞고 내용이 과한 것이라, 에러를
        // 돌려줄 통로(UnitOfWork)가 있는 핸들러가 판단한다 -- PlayerMail이 MailTextTooLong으로
        // 끊는다. 채팅과 다른 이유: 채팅은 UnitOfWork가 없어 돌려줄 길이 없다.
    struct C2ZMailAdd
    {
        static constexpr PacketId kPacketId = PacketId::C2ZMailAdd;
        std::string title;
        std::string body;
        int64_t durationSec{};

        [[nodiscard]] bool Parse(const std::span<const byte> payload)
        {
            Core::BinaryReader binaryReader(payload);
            return binaryReader.ReadString(title) && binaryReader.ReadString(body)
                && binaryReader.Read(durationSec);
        }
    };

    struct C2ZMailDel
    {
        static constexpr PacketId kPacketId = PacketId::C2ZMailDel;
        MailId mailId;

        [[nodiscard]] bool Parse(const std::span<const byte> payload)
        {
            // MailId는 int64 하나를 감싼 값이라 와이어에서도 8바이트 그대로다
            // (Server/Core/Src/Base/StrongId.h).
            MailId::ValueType value{};
            if (payload.size() < sizeof(value))
            {
                return false;
            }
            std::memcpy(&value, payload.data(), sizeof(value));
            mailId = MailId{value};
            return true;
        }
    };

    struct C2ZMailBuy
    {
        static constexpr PacketId kPacketId = PacketId::C2ZMailBuy;
        std::string title;
        std::string body;
        int64_t durationSec{};
        int64_t price{};

        [[nodiscard]] bool Parse(const std::span<const byte> payload)
        {
            Core::BinaryReader binaryReader(payload);
            return binaryReader.ReadString(title) && binaryReader.ReadString(body)
                && binaryReader.Read(durationSec) && binaryReader.Read(price);
        }
    };

    // 공격 요청. 기술 번호가 표에 있는지는 형식이 아니라 내용이라 핸들러가 본다(EAttackReject).
    struct C2ZAttack
    {
        static constexpr PacketId kPacketId = PacketId::C2ZAttack;
        UnitId target;
        ESkill skill{};

        [[nodiscard]] bool Parse(const std::span<const byte> payload)
        {
            Core::BinaryReader binaryReader(payload);
            return binaryReader.Read(target) && binaryReader.Read(skill);
        }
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
