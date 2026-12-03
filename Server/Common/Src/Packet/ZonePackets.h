#pragma once

#include "Server/Common/Src/PacketId.h"

#include "Server/Core/Src/Packet/BinaryReader.h"
#include "Server/Core/Src/Packet/BinaryWriter.h"

#include "Server/Common/Src/Combat.h"
#include "Server/Common/Src/Ids.h"

namespace Common
{
    // 고정 레이아웃 페이로드들.
    // Chat은 의도적으로 고정 구조체가 없다 -- 크기가 가변적이라서 BinaryWriter::WriteString /
    // BinaryReader::ReadString으로 길이 접두 문자열을 직접 쓰고 읽는다.
#pragma pack(push, 1)
    struct Position
    {
        float x;
        float y;
    };

    struct Z2CEnterZoneNotify
    {
        static constexpr PacketId kPacketId = PacketId::Z2CEnterZoneNotify;
        // 로그인이 확정한 DB의 player_id(RUID). **재접속해도 같다.**
        PlayerId playerId;

        // 이 클라이언트의 세션 id. **playerId와 용도가 다르다** -- Z2CChatNotify 가 "누가" 보냈는지를
        // 이 값으로 싣기 때문에, 클라이언트가 그 통지들 중 자기 것을 가려내려면 이 값이 필요하다.
        // 유닛 통지(이동·전투·시야)는 playerId(= 유닛 id)로 가려낸다.
        //
        // 예전에는 playerId 가 clientSessionId 를 uint32 로 자른 값이라 하나로 둘 다
        // 됐는데, 그건 우연이었고 재접속하면 playerId 가 바뀌는 결함이기도 했다.
        uint64_t clientSessionId;

        ZoneId zoneId;
    };

    // Mail 요청의 결과는 고정 구조체가 아니라 Z2CTaskResult(UnitOfWork 태스크 스트림)로
    // 돌아간다 -- 응답 구조체를 콘텐츠마다 새로 만드는 대신, 클라이언트가 서버와 같은
    // 태스크 목록을 그대로 적용하는 방식이다(Server/Common/Src/TaskKind.h 참고).

    // 이동 통지. **요청(C2ZMove)과 본문이 다르다** -- 받는 쪽은 "누가" 움직였는지 알아야 해서
    // 유닛 id 가 앞에 붙는다. 플레이어의 유닛 id 는 playerId 와 같고(입장 통지로 자기 것을 안다),
    // 몬스터도 같은 통지로 움직인다. 고정 레이아웃이라 Serialize() 가 필요 없다.
    struct Z2CMoveNotify
    {
        static constexpr PacketId kPacketId = PacketId::Z2CMoveNotify;

        UnitId unitId;
        Position position;
    };

    // 시야에 들어온 유닛 하나. 처음 보는 유닛을 그리는 데 필요한 것 전부다.
    struct UnitAppearInfo
    {
        UnitId unitId;
        EUnitKind kind;
        Position position;
        int32_t hp;
        int32_t maxHp;
    };

    // 공격 한 번의 결과. 대상 둘레에 보낸다. targetHp 가 0 이면 이 공격으로 죽었다.
    struct Z2CAttackNotify
    {
        static constexpr PacketId kPacketId = PacketId::Z2CAttackNotify;

        UnitId attacker;
        UnitId target;
        ESkill skill;
        int32_t damage;
        int32_t targetHp;
    };

    // 공격이 받아들여지지 않았다. 공격한 사람에게만 간다.
    struct Z2CAttackRejected
    {
        static constexpr PacketId kPacketId = PacketId::Z2CAttackRejected;

        UnitId target;
        ESkill skill;
        EAttackReject reason;
    };

    // 죽었던 유닛이 다시 일어났다. 몬스터는 처음 자리로 돌아가므로 좌표가 같이 온다.
    struct Z2CRespawnNotify
    {
        static constexpr PacketId kPacketId = PacketId::Z2CRespawnNotify;

        UnitId unitId;
        Position position;
        int32_t hp;
    };
#pragma pack(pop)

    static_assert(sizeof(UnitAppearInfo) == 25, "클라이언트(Protocol.cs)가 같은 크기로 읽는다");

    // 시야에 들어온 유닛들. 개수(uint16) + UnitAppearInfo 목록. 입장 직후엔 둘레 전원이 한 통에 온다.
    struct Z2CUnitAppear
    {
        static constexpr PacketId kPacketId = PacketId::Z2CUnitAppear;

        // 한 통에 싣는 상한. 25바이트 x 256 = 6.4KB 로 프레임 본문 상한(8KB)과 릴레이 봉투 안에 들어간다.
        // 더 많으면 보내는 쪽이 나눠 보낸다.
        static constexpr size_t kMaxUnits = 256;

        std::vector<UnitAppearInfo> units;

        [[nodiscard]] std::vector<byte> Serialize() const
        {
            Core::BinaryWriter binaryWriter;
            binaryWriter.Write(static_cast<uint16_t>(units.size()));
            for (const auto& unit : units)
            {
                binaryWriter.Write(unit);
            }
            return binaryWriter.MoveBuffer();
        }

        [[nodiscard]] bool Parse(const std::span<const byte> payload)
        {
            Core::BinaryReader binaryReader(payload);
            uint16_t count = 0;
            if (!binaryReader.Read(count))
            {
                return false;
            }
            units.resize(count);
            return std::ranges::all_of(units, [&binaryReader](auto& unit) { return binaryReader.Read(unit); });
        }
    };

    // 시야에서 빠진 유닛 id 들. 개수(uint16) + UnitId 목록.
    struct Z2CUnitDisappear
    {
        static constexpr PacketId kPacketId = PacketId::Z2CUnitDisappear;

        static constexpr size_t kMaxUnits = 512;   // 8바이트 x 512 = 4KB

        std::vector<UnitId> unitIds;

        [[nodiscard]] std::vector<byte> Serialize() const
        {
            Core::BinaryWriter binaryWriter;
            binaryWriter.Write(static_cast<uint16_t>(unitIds.size()));
            for (const auto unitId : unitIds)
            {
                binaryWriter.Write(unitId);
            }
            return binaryWriter.MoveBuffer();
        }

        [[nodiscard]] bool Parse(const std::span<const byte> payload)
        {
            Core::BinaryReader binaryReader(payload);
            uint16_t count = 0;
            if (!binaryReader.Read(count))
            {
                return false;
            }
            unitIds.resize(count);
            return std::ranges::all_of(unitIds, [&binaryReader](auto& unitId) { return binaryReader.Read(unitId); });
        }
    };

    // 채팅 통지. 문자열이 있어 고정 레이아웃이 아니므로 **자기 바이트를 직접 만든다**
    // (Common::ToBytes 가 Serialize() 를 보고 갈라준다).
    struct Z2CChatNotify
    {
        static constexpr PacketId kPacketId = PacketId::Z2CChatNotify;

        uint32_t senderSessionId{};
        std::string message;

        void Set(const uint32_t sender, std::string text)
        {
            senderSessionId = sender;
            message = std::move(text);
        }

        [[nodiscard]] std::vector<byte> Serialize() const
        {
            Core::BinaryWriter binaryWriter;
            binaryWriter.Write(senderSessionId);
            binaryWriter.WriteString(message);
            return binaryWriter.MoveBuffer();
        }
    };

    // UnitOfWork 하나의 결말. 성공이면 적용된 태스크 목록이, 실패면 에러 코드만 실린다.
    //
    //   int32 errorCode, uint16 requestPacketId, int64 requestId, 태스크 스트림 바이트
    //
    // **requestId 가 태스크 스트림 "밖"에 있는 이유**: 실패하면 스트림이 비어서, 안에 넣으면
    // 클라이언트가 실패한 요청을 짝지을 수 없다. 성공/실패 어느 쪽이든 헤더 자리에 실린다.
    //
    // 콘텐츠마다 Ack 패킷을 따로 만들지 않는 자리다 -- 받는 쪽은 같은 태스크 목록을 자기
    // 메모리에 적용해서 서버와 동기화한다.
    //
    // **수명 주의**: `taskStream` 은 복사가 아니다. 보낼 때는 호출부의 버퍼를, 받을 때는
    // 수신 버퍼를 가리킨다. 이 구조체보다 오래 살려야 하면 호출부가 복사한다.
    struct Z2CTaskResult
    {
        static constexpr PacketId kPacketId = PacketId::Z2CTaskResult;

        int32_t errorCode{};
        uint16_t requestPacketId{};
        int64_t requestId{};
        std::span<const byte> taskStream;

        [[nodiscard]] std::vector<byte> Serialize() const
        {
            Core::BinaryWriter binaryWriter;
            binaryWriter.Write(errorCode);
            binaryWriter.Write(requestPacketId);
            binaryWriter.Write(requestId);
            binaryWriter.WriteBytes(taskStream);
            return binaryWriter.MoveBuffer();
        }

        [[nodiscard]] bool Parse(const std::span<const byte> payload)
        {
            Core::BinaryReader binaryReader(payload);
            if (!binaryReader.Read(errorCode) || !binaryReader.Read(requestPacketId)
                || !binaryReader.Read(requestId))
            {
                return false;
            }

            // 남은 전부가 태스크 스트림이다. 실패한 요청은 여기가 비어 있다.
            taskStream = binaryReader.RemainingBytes();
            return true;
        }
    };
}
