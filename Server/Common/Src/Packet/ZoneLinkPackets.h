#pragma once

#include "Server/Common/Src/PacketId.h"

#include "Server/Common/Src/CurrencyInfo.h"
#include "Server/Common/Src/Ids.h"
#include "Server/Common/Src/MailInfo.h"
#include "Server/Common/Src/Packet/ZonePackets.h"

#include "Server/Core/Src/Packet/ByteReader.h"
#include "Server/Core/Src/Packet/ByteWriter.h"

// World <-> Zone 링크의 패킷. 모두 필드를 SERIALIZE_FIELDS 에 적은 순서대로 싣는다.
namespace Common
{
    // 존이 자기 담당 사각형을 알려온다. World는 이 사각형만으로 라우팅하므로 존 배치 규칙
    // (격자든 CSV든)을 알 필요가 없다 -- 배치를 바꿔도 World 코드는 그대로다.
    //
    // 채널이 다르면 같은 zoneId 를 여러 프로세스가 등록한다. World 는 (zoneId, channel) 로 가른다.
    struct Z2WZoneRegister
    {
        static constexpr PacketId kPacketId = PacketId::Z2WZoneRegister;

        ZoneId zoneId;
        ChannelId channel;
        float xMin{};
        float xMax{};
        float yMin{};
        float yMax{};

        SERIALIZE_FIELDS(zoneId, channel, xMin, xMax, yMin, yMax)
    };

    // 플레이어 한 명을 이 존에 들여보내는 요청(W2ZEnterZone, Packet/WorldPackets.h)의 머리.
    // 존의 수신 단계는 주인(playerId)을 알려고 이것만 먼저 읽는다.
    struct W2ZEnterZoneHead
    {
        // **목표 존.** 한 Zone 프로세스가 존 여러 개를 호스팅하므로 어디로 들어갈지 명시한다.
        ZoneId zoneId;
        uint64_t clientSessionId{};

        // 로그인이 확정한 DB의 player_id(RUID). **clientSessionId 파생값이 아니다** --
        // 예전에는 uint32였고 세션 id를 잘라 넣고 있어서 재접속할 때마다 값이 바뀌었다.
        PlayerId playerId;

        float x{};
        float y{};

        SERIALIZE_FIELDS(zoneId, clientSessionId, playerId, x, y)
    };

    // 존이 "이 플레이어가 내 사각형을 벗어났다"고 올린다. **필드는 W2ZEnterZoneHead와 같지만
    // zoneId의 뜻이 반대다** -- 목표 존이 아니라 보내는 쪽(현재) 존이고, World 로그용일 뿐
    // 실제 라우팅 대상은 x/y로 정해진다. 그래서 구조체를 따로 둔다(ToEnterZoneHead가 그 경계다).
    struct Z2WZoneTransfer
    {
        static constexpr PacketId kPacketId = PacketId::Z2WZoneTransfer;

        ZoneId zoneId;  // 보내는 쪽(현재) 존
        uint64_t clientSessionId{};
        PlayerId playerId;
        float x{};
        float y{};

        SERIALIZE_FIELDS(zoneId, clientSessionId, playerId, x, y)
    };

    struct W2ZLeaveZone
    {
        static constexpr PacketId kPacketId = PacketId::W2ZLeaveZone;

        // **존의 색인 키라 반드시 있어야 한다.** 존은 유닛을 playerId 로 들고 있어서
        // clientSessionId 만으로는 누구를 뺄지 찾을 수 없다.
        PlayerId playerId;
        uint64_t clientSessionId{};

        SERIALIZE_FIELDS(playerId, clientSessionId)
    };

    // 존이 W2ZLeaveZone 을 끝냈다는 응답. **두 단계 퇴장의 두 번째 단계다** -- World 는 접속
    // 종료를 받아도 캐시를 바로 지우지 않고 이 응답을 기다린다. 존은 그 사람의 변경을 모두
    // 보낸 뒤에 이걸 보내므로(같은 링크라 순서가 유지된다), 종료 직전 요청의 UnitOfWork 가
    // 캐시보다 늦게 도착해 버려지는 일이 없다.
    //
    // 플레이어가 존에 없었어도 보낸다 -- World 는 이 응답이 와야 캐시를 지운다.
    struct Z2WLeaveZoneDone
    {
        static constexpr PacketId kPacketId = PacketId::Z2WLeaveZoneDone;

        PlayerId playerId;  // 맨 앞이어야 한다 -- World 가 여기서 주인을 뽑는다
        uint64_t clientSessionId{};
        ZoneId zoneId;      // 응답한 존. 핸드오프로 떠난 존의 응답과 가르는 데 쓴다

        SERIALIZE_FIELDS(playerId, clientSessionId, zoneId)
    };

    // 핸드오프 요청을 입장 요청으로 바꾼다. **zoneId의 뜻이 "보낸 존"에서 "목표 존"으로
    // 뒤집히는 지점**이라, 목표를 인자로 받아 반드시 덮어쓰게 했다 -- 같은 필드라고
    // 그냥 재해석하면 존이 자기가 보낸 zoneId로 되돌아오는 버그가 조용히 생긴다.
    [[nodiscard]] inline W2ZEnterZoneHead ToEnterZoneHead(const Z2WZoneTransfer& transfer,
                                                          const ZoneId targetZoneId) noexcept
    {
        return W2ZEnterZoneHead{
            .zoneId = targetZoneId,
            .clientSessionId = transfer.clientSessionId,
            .playerId = transfer.playerId,
            .x = transfer.x,
            .y = transfer.y,
        };
    }

    // 존이 적용한 변경 묶음. 태스크는 Common::TaskRecord(Packet/ZonePackets.h) 목록이다.
    //
    // **전부 읽히지 않으면 실패다(부분 성공이 없다).** 예전에는 핸들러가 루프 안에서 읽다가
    // 잘리면 `break` 했는데, 그 루프가 이미 열린 트랜잭션(AutoSpCommands) 안이라 **앞쪽 태스크만
    // 커밋되고 뒤쪽은 조용히 사라졌다.** 우편 지급 + 골드 차감 중 차감만 남는 식이다. 해석을
    // 디스패치 앞(FromBytes)에 두면 잘린 스트림은 아무것도 적용하지 않고 버려진다.
    //
    // **모르는 kind 는 여기서 막지 않는다.** 길이 접두 덕에 건너뛸 수 있어서, 서버 버전이
    // 섞여도 아는 태스크는 정상 처리된다. "아는 종류인가"는 핸들러가 판단한다.
    struct Z2WUnitOfWorkStream
    {
        static constexpr PacketId kPacketId = PacketId::Z2WUnitOfWorkStream;

        PlayerId playerId;  // 맨 앞이어야 한다 -- World 가 여기서 주인을 뽑는다
        int64_t requestId{};
        uint64_t ownerId{};
        std::vector<TaskRecord> tasks;

        SERIALIZE_FIELDS(playerId, requestId, ownerId, tasks)
    };
}
