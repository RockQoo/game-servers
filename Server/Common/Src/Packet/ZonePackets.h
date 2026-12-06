#pragma once

#include "Server/Common/Src/PacketId.h"
#include "Server/Common/Src/Packet/RelayEnvelope.h"
#include "Server/Core/Src/Packet/PacketHeader.h"

#include "Server/Core/Src/Packet/ByteReader.h"
#include "Server/Core/Src/Packet/ByteWriter.h"

#include "Server/Common/Src/Combat.h"
#include "Server/Common/Src/CurrencyInfo.h"
#include "Server/Common/Src/Ids.h"
#include "Server/Common/Src/ItemInfo.h"
#include "Server/Common/Src/LevelInfo.h"
#include "Server/Common/Src/MailInfo.h"

namespace Common
{
    // Zone 이 클라이언트에게 보내는 패킷. 모두 필드를 SERIALIZE_FIELDS 에 적은 순서대로 싣는다
    // (빈틈 없이 필드 크기만큼, Core/Src/Packet/ByteTraits.h). 만들 때는 지정 초기화로 쓴다.
    struct Position
    {
        float x{};
        float y{};

        SERIALIZE_FIELDS(x, y)
    };

    struct Z2CEnterZoneNotify
    {
        static constexpr PacketId kPacketId = PacketId::Z2CEnterZoneNotify;

        // 로그인이 확정한 DB의 player_id(RUID). **재접속해도 같다.** 유닛 id 와 같아서, 클라이언트는
        // 이동·전투·시야·채팅 통지 중 자기 것을 이 값으로 가려낸다.
        PlayerId playerId;
        ZoneId zoneId;

        SERIALIZE_FIELDS(playerId, zoneId)
    };

    // Mail 요청의 결과는 고정 구조체가 아니라 Z2CTaskResult(UnitOfWork 태스크 스트림)로
    // 돌아간다 -- 응답 구조체를 콘텐츠마다 새로 만드는 대신, 클라이언트가 서버와 같은
    // 태스크 목록을 그대로 적용하는 방식이다(Server/Common/Src/TaskKind.h 참고).

    // 유닛 하나의 확정된 위치(와이어 16바이트).
    struct UnitMove
    {
        UnitId unitId;
        Position position;

        SERIALIZE_FIELDS(unitId, position)
    };

    // 이동 통지. **존 틱마다, 받는 사람마다 한 통**: 그 틱에 위치가 확정된 유닛 중 받는 사람 시야 안의 것을 모은다.
    // 개수(uint16) + UnitMove 목록. 입력마다 보내지 않는다 -- 한 틱에 입력이 여러 번 와도 확정 위치는 하나이고,
    // 둘레가 몰리면 "움직인 사람 x 보는 사람" 통이 "보는 사람" 통으로 준다(Docs/send-batching.html).
    // **요청(C2ZMove)과 본문이 다르다** -- 받는 쪽은 "누가" 움직였는지 알아야 해서 유닛 id 가 붙는다. 플레이어의
    // 유닛 id 는 playerId 와 같고(입장 통지로 자기 것을 안다), 자기 이동 확인도 이 통지로 온다. 몬스터도 같다.
    struct Z2CMoveNotify
    {
        static constexpr PacketId kPacketId = PacketId::Z2CMoveNotify;

        // 한 통에 싣는 상한. 16바이트 x 256 = 4KB 로 프레임 본문 상한(8KB)과 릴레이 봉투 안에 들어간다.
        static constexpr size_t kMaxUnits = 256;

        std::vector<UnitMove> moves;

        SERIALIZE_FIELDS(moves)
    };

    // 시야에 들어온 유닛 하나. 처음 보는 유닛을 그리는 데 필요한 것 전부다(와이어 27바이트).
    struct UnitAppearInfo
    {
        UnitId unitId;
        EUnitKind kind{};
        uint8_t variant{};   // 종류 안의 모양. 몬스터는 MonsterTemplateId(monsters.csv id), 플레이어는 직업(ECharacterClass,
                             // classes.csv id -- 머리 위 이름 옆 직업 표시), 룻은 EItemType(0 = 골드)
        Position position;
        int32_t hp{};
        int32_t maxHp{};
        uint8_t level{};     // 플레이어 레벨(머리 위 "Lv N", Docs/levels.html). 몬스터·룻은 0(그리지 않는다)

        SERIALIZE_FIELDS(unitId, kind, variant, position, hp, maxHp, level)
    };

    // 공격 한 번의 결과. 대상의 시야 Near(3x3)에 보내고, 죽인 한 방(targetHp 0)만 Far(5x5 테두리)까지 보낸다.
    // attackerAt·targetAt 은 서버가 사거리 판정(1단계)에 쓴 두 위치다. 클라이언트가 자기 화면의 위치와 나란히 그려
    // "서버는 어디서 맞았다고 봤나"를 확인한다(경계 너머 대상이면 targetAt 은 고스트 위치). 뒤에 붙여 옛 읽기도 앞 25바이트는 그대로다.
    struct Z2CAttackNotify
    {
        static constexpr PacketId kPacketId = PacketId::Z2CAttackNotify;

        UnitId attacker;
        UnitId target;
        SkillId skill;
        int32_t damage{};
        int32_t targetHp{};
        Position attackerAt;
        Position targetAt;

        SERIALIZE_FIELDS(attacker, target, skill, damage, targetHp, attackerAt, targetAt)
    };

    // 공격이 받아들여지지 않았다. 공격한 사람에게만 간다.
    struct Z2CAttackRejected
    {
        static constexpr PacketId kPacketId = PacketId::Z2CAttackRejected;

        UnitId target;
        SkillId skill;
        EAttackReject reason{};

        SERIALIZE_FIELDS(target, skill, reason)
    };

    // 시전·투사체 통지. 결과(피해)가 나기 **전에** 둘레에 "무엇이 오는가"를 알린다(Docs/combat-sync.html). 시전자 둘레 Near(3x3)에 보내고,
    // 시전자가 경계 띠 안이면 고스트 이벤트로 옆 존의 관찰자에게도 같은 범위로 간다. 결과는 따로 Z2CAttackNotify 로 온다.
    //   CastStart   durationMs = 시전 시간. aimAt = 시전 시작 때 정한 조준점(원 중심 또는 부채꼴·직선 방향의 대상 위치)
    //   CastCancel  시전이 취소됐다(움직임·죽음·존 이동). 판정하지 않는다
    //   Launch      투사체가 떠났다. durationMs = 날아가는 시간(거리 / 속도). 닿는 틱에 판정한다
    struct Z2CSkillNotify
    {
        static constexpr PacketId kPacketId = PacketId::Z2CSkillNotify;

        UnitId caster;
        UnitId target;           // 대상 없는 기술(시전자 둘레 원)은 0
        SkillId skill;
        ESkillPhase phase{};
        int32_t durationMs{};
        Position casterAt;
        Position aimAt;

        SERIALIZE_FIELDS(caster, target, skill, phase, durationMs, casterAt, aimAt)
    };

    // 죽었던 유닛이 다시 일어났다. 몬스터는 처음 자리로 돌아가므로 좌표가 같이 온다.
    struct Z2CRespawnNotify
    {
        static constexpr PacketId kPacketId = PacketId::Z2CRespawnNotify;

        UnitId unitId;
        Position position;
        int32_t hp{};

        SERIALIZE_FIELDS(unitId, position, hp)
    };

    // 레벨이 올랐다. 오른 사람 둘레(Near + Far)와 경계 너머 고스트 둘레에 보낸다 -- 둘레는 머리 위 "Lv N"·HP 막대를 고치고,
    // 본인은 화면에 알린다. 본인의 경험치·레벨 숫자는 같은 일의 Z2CTaskResult(LevelUpdate 태스크)가 정답이다(이 통지는 둘레 표시용).
    // hp·maxHp 는 오른 뒤 값이다(최대 HP 가 늘고, 살아 있으면 가득 찬다 -- LevelModel 주석).
    struct Z2CLevelUpNotify
    {
        static constexpr PacketId kPacketId = PacketId::Z2CLevelUpNotify;

        UnitId unitId;
        uint8_t level{};
        int32_t hp{};
        int32_t maxHp{};

        SERIALIZE_FIELDS(unitId, level, hp, maxHp)
    };

    // 입장 때 내 콘텐츠의 시작 상태. **존 입장 통지 바로 뒤에 한 번** 보내고, 그 뒤의 변경은 Z2CTaskResult 의 태스크로만 온다
    // (클라이언트는 이 값 위에 태스크를 그대로 적용한다). 존을 옮길 때마다 다시 오므로 받으면 통째로 덮는다.
    // 우편은 최신(mailId 큰 것)부터 프레임에 들어가는 만큼만 싣는다 -- 100통 x 본문 1KB 는 한 통(8KB)에 안 들어간다.
    // totalMails 는 **존이 들고 있는** 우편 수(여기서 자르기 전)다. World 가 입장 패킷을 만들 때 이미 프레임에 맞춰 잘라 낸 오래된
    // 우편(FitMailsInFrame, 경고 로그)은 존에 오지 않으므로 이 수에도 들지 않는다 -- 클라이언트가 보이는 "못 받은 통 수"는 존이 한 통에
    // 못 실은 것만이다.
    struct Z2CPlayerSnapshot
    {
        static constexpr PacketId kPacketId = PacketId::Z2CPlayerSnapshot;

        LevelInfo level;   // 레벨·경험치(맨 앞 5바이트). 로그인 결과(W2CLogin)에도 있지만 존을 옮길 때마다 여기서 다시 맞춘다
        std::vector<CurrencyInfo> currencies;
        std::vector<ItemInfo> items;
        uint16_t totalMails{};
        std::vector<MailInfo> mails;

        SERIALIZE_FIELDS(level, currencies, items, totalMails, mails)
    };

    // 스냅샷의 우편을 한 프레임에 들어가게 자른다(뒤쪽 = 오래된 것부터 버림). totalMails 는 여기서 자르기 전 개수로 채운다.
    // 예산 = 본문 상한 - 릴레이 봉투(Zone -> World -> Gateway 홉마다 하나씩 다시 씌우므로 한 겹만 뺀다).
    inline void FitSnapshotMails(Z2CPlayerSnapshot& snapshot)
    {
        snapshot.totalMails = static_cast<uint16_t>(std::min<size_t>(snapshot.mails.size(), UINT16_MAX));

        const size_t budget = Core::PacketHeader::MaxBodySize() - kRelayEnvelopeBytes;
        Core::ByteWriter fixed;
        fixed << snapshot.level << snapshot.currencies << snapshot.items << snapshot.totalMails << uint16_t{};   // 마지막은 우편 개수 자리
        size_t used = fixed.Size();

        size_t keep = 0;
        for (const auto& mail : snapshot.mails)
        {
            Core::ByteWriter one;
            one << mail;
            if (used + one.Size() > budget)
            {
                break;
            }
            used += one.Size();
            ++keep;
        }
        snapshot.mails.resize(keep);
    }

    // 시야에 들어온 유닛들. 개수(uint16) + UnitAppearInfo 목록. 입장 직후엔 둘레 전원이 한 통에 온다.
    struct Z2CUnitAppear
    {
        static constexpr PacketId kPacketId = PacketId::Z2CUnitAppear;

        // 한 통에 싣는 상한. 27바이트 x 256 = 6.9KB 로 프레임 본문 상한(8KB)과 릴레이 봉투 안에 들어간다(PacketFormatTest).
        // 더 많으면 보내는 쪽이 나눠 보낸다.
        static constexpr size_t kMaxUnits = 256;

        std::vector<UnitAppearInfo> units;

        SERIALIZE_FIELDS(units)
    };

    // 시야에서 빠진 유닛 id 들. 개수(uint16) + UnitId 목록.
    struct Z2CUnitDisappear
    {
        static constexpr PacketId kPacketId = PacketId::Z2CUnitDisappear;

        static constexpr size_t kMaxUnits = 512;   // 8바이트 x 512 = 4KB

        std::vector<UnitId> unitIds;

        SERIALIZE_FIELDS(unitIds)
    };

    // 채팅 통지. 보낸 사람(playerId) + 길이 접두 문자열.
    struct Z2CChatNotify
    {
        static constexpr PacketId kPacketId = PacketId::Z2CChatNotify;

        PlayerId senderPlayerId;
        std::string message;

        SERIALIZE_FIELDS(senderPlayerId, message)
    };

    // UnitOfWork 태스크 하나. `kind` 의 뜻은 Common::TaskKind.h 가 정하고, `payload` 의 내용은 그 kind 가
    // 정한다 -- 패킷은 해석하지 않는다. payload 앞에 길이가 붙어서, 모르는 kind 는 읽는 쪽이 건너뛸 수 있다.
    // World 로 가는 Z2WUnitOfWorkStream 과 클라이언트로 가는 Z2CTaskResult 가 같은 목록을 싣는다.
    struct TaskRecord
    {
        uint16_t kind{};
        std::vector<byte> payload;

        SERIALIZE_FIELDS(kind, payload)
    };

    // UnitOfWork 하나의 결말. 성공이면 적용된 태스크 목록이, 실패면 에러 코드만 실린다.
    //
    // **requestId 가 태스크 목록 "밖"에 있는 이유**: 실패하면 스트림이 비어서, 안에 넣으면
    // 클라이언트가 실패한 요청을 짝지을 수 없다. 성공/실패 어느 쪽이든 헤더 자리에 실린다.
    //
    // 콘텐츠마다 Ack 패킷을 따로 만들지 않는 자리다 -- 받는 쪽은 같은 태스크 목록을 자기
    // 메모리에 적용해서 서버와 동기화한다.
    struct Z2CTaskResult
    {
        static constexpr PacketId kPacketId = PacketId::Z2CTaskResult;

        int32_t errorCode{};
        uint16_t requestPacketId{};
        int64_t requestId{};
        std::vector<TaskRecord> tasks;

        SERIALIZE_FIELDS(errorCode, requestPacketId, requestId, tasks)
    };
}
