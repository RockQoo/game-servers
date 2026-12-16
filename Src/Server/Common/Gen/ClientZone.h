// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/client-zone.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "Server/Common/Gen/Bot.h"
#include "Server/Common/Gen/Combat.h"
#include "Server/Common/Gen/Ids.h"
#include "Server/Common/Gen/Info.h"
#include "Server/Common/Gen/Move.h"
#include "Server/Common/Gen/Packet.h"
#include "Server/Core/Src/Packet/ByteReader.h"
#include "Server/Core/Src/Packet/ByteWriter.h"
#include "Server/Core/Src/Packet/PacketVisit.h"

namespace Common
{
    struct Position
    {
        static constexpr size_t kWireBytes = 8;   // 와이어 고정 크기(생성기 계산)

        float x{};
        float y{};

        SERIALIZE_FIELDS(x, y)
    };

    // 길이 1 인 방향(월드 x·y). 위치(Position)와 섞어 쓰지 않게 따로 둔다.
    struct Direction
    {
        static constexpr size_t kWireBytes = 8;   // 와이어 고정 크기(생성기 계산)

        float x{};
        float y{};

        SERIALIZE_FIELDS(x, y)
    };

    // 유닛 하나의 확정된 위치(와이어 16바이트).
    struct UnitMove
    {
        static constexpr size_t kWireBytes = 16;   // 와이어 고정 크기(생성기 계산)

        UnitId unitId{};
        Position position{};

        SERIALIZE_FIELDS(unitId, position)
    };

    // 시야에 들어온 유닛 하나. 처음 보는 유닛을 그리는 데 필요한 것 전부다(와이어 29바이트).
    struct UnitAppearInfo
    {
        static constexpr size_t kWireBytes = 29;   // 와이어 고정 크기(생성기 계산)

        UnitId unitId{};
        EUnitKind kind{};
        // 종류 안의 모양. 몬스터는 MonsterTemplateId(monsters.csv id), 플레이어는 직업(ECharacterClass,
        // classes.csv id -- 머리 위 이름 옆 직업 표시), 룻은 아이템 번호(items.csv id, 그래서 아이템 id 는 255 까지, 0 = 골드)
        uint8_t variant{};
        Position position{};
        int32_t hp{};
        int32_t maxHp{};
        // 플레이어 레벨(머리 위 "Lv N", Docs/levels.html). 몬스터·룻은 0(그리지 않는다)
        uint8_t level{};
        // 서버 봇이 조종하는 플레이어면 그 종류(Docs/offline-mode.html). 사람·몬스터·룻은 None
        EBotKind botKind{};
        // 그 봇이 마지막으로 알린 상태(나중에 시야에 들어온 사람도 머리 위 표시를 바로 그리게). 봇이 아니면 None
        EBotState botState{};

        SERIALIZE_FIELDS(unitId, kind, variant, position, hp, maxHp, level, botKind, botState)
    };

    // 왕복 확인용. data 는 **해석하지 않는 바이트**다(개수 uint16 + 바이트) -- 받은 것을 그대로 되돌려
    // 보내는 것이 이 패킷의 전부라, 문자열로 규정하지 않는다.
    struct C2ZEcho
    {
        static constexpr PacketId kPacketId = PacketId::C2ZEcho;

        std::vector<std::byte> data{};

        SERIALIZE_FIELDS(data)
    };

    // 길이 상한·UTF-8 은 핸들러가 본다(PlayerStreamHandler::HandleChat).
    struct C2ZChat
    {
        static constexpr PacketId kPacketId = PacketId::C2ZChat;

        std::string message{};

        SERIALIZE_FIELDS(message)
    };

    struct C2ZMove
    {
        static constexpr PacketId kPacketId = PacketId::C2ZMove;
        static constexpr size_t kWireBytes = 8;   // 와이어 고정 크기(생성기 계산)

        Position move{};

        SERIALIZE_FIELDS(move)
    };

    // 회피 이동. 클라이언트는 보내는 즉시 도착 좌표로 옮기고 다음 이동부터 그 자리에서 잰다(같은 연결이라 앞서 보낸 이동이 먼저 처리된다).
    // 받으면 서버가 DodgeInvulnMs 동안 피해를 받지 않는다(판정 시각 기준). 거절이면 Z2CMoveCorrect 로 되돌린다.
    struct C2ZDodge
    {
        static constexpr PacketId kPacketId = PacketId::C2ZDodge;
        static constexpr size_t kWireBytes = 8;   // 와이어 고정 크기(생성기 계산)

        Position to{};

        SERIALIZE_FIELDS(to)
    };

    // 우편 요청. 길이 상한·UTF-8 은 핸들러(PlayerMail)가 보고 MailTextTooLong / MailInvalidText 로 답한다.
    struct C2ZMailAdd
    {
        static constexpr PacketId kPacketId = PacketId::C2ZMailAdd;

        std::string title{};
        std::string body{};
        int64_t durationSec{};

        SERIALIZE_FIELDS(title, body, durationSec)
    };

    struct C2ZMailDel
    {
        static constexpr PacketId kPacketId = PacketId::C2ZMailDel;
        static constexpr size_t kWireBytes = 8;   // 와이어 고정 크기(생성기 계산)

        // int64 하나를 감싼 값이라 와이어에서도 8바이트 그대로다
        MailId mailId{};

        SERIALIZE_FIELDS(mailId)
    };

    struct C2ZMailBuy
    {
        static constexpr PacketId kPacketId = PacketId::C2ZMailBuy;

        std::string title{};
        std::string body{};
        int64_t durationSec{};
        int64_t price{};

        SERIALIZE_FIELDS(title, body, durationSec, price)
    };

    // 공격 요청. 기술 번호가 표에 있는지는 형식이 아니라 내용이라 핸들러가 본다(EAttackReject). 대상 없는 기술(자기 둘레 원)은 대상 0.
    // 대상이 0 이어도 부채꼴·직선·원(대상 자리) 기술은 aimDir 쪽으로 나간다(원은 그쪽으로 range 만큼 앞). 한 대상(single)은 대상이 있어야 한다.
    struct C2ZAttack
    {
        static constexpr PacketId kPacketId = PacketId::C2ZAttack;
        static constexpr size_t kWireBytes = 17;   // 와이어 고정 크기(생성기 계산)

        UnitId target{};
        SkillId skill{};
        // 캐릭터가 보는 방향(길이 1, Skills.AimDirectionTolerance 안). 늘 채운다 -- 틀리면 BadAim. 대상이 있으면 서버는 지금처럼 대상 자리로 조준하고
        // 이 값은 대상이 없을 때만 쓴다. 조준점이 아니라 방향인 까닭: 서버는 자기가 아는 시전자 위치에서 재므로 클라이언트 위치와 조금 달라도 방향이 그대로다
        Direction aimDir{};

        SERIALIZE_FIELDS(target, skill, aimDir)
    };

    // 봇이 지금 하는 일이 바뀌었다(바뀔 때만 보낸다). 존은 World 가 봇으로 표시한 접속(W2ZEnterZone::botKind)이 보낸 것만 받아
    // 저장하고 둘레에 Z2CBotStateNotify 로 알린다. 사람이 보낸 것은 버리고 Warning 을 남긴다.
    struct C2ZBotState
    {
        static constexpr PacketId kPacketId = PacketId::C2ZBotState;
        static constexpr size_t kWireBytes = 1;   // 와이어 고정 크기(생성기 계산)

        EBotState state{};

        SERIALIZE_FIELDS(state)
    };

    // 룻 줍기. 결과는 UnitOfWork 결과(Z2CTaskResult)로 온다 -- 성공이면 골드·아이템 태스크, 실패면 오류 코드만.
    struct C2ZPickup
    {
        static constexpr PacketId kPacketId = PacketId::C2ZPickup;
        static constexpr size_t kWireBytes = 8;   // 와이어 고정 크기(생성기 계산)

        UnitId loot{};

        SERIALIZE_FIELDS(loot)
    };

    // Echo 응답. **요청과 id 를 공유하지 않는다**(한 id 는 한 방향) -- data 는 받은 것 그대로다.
    struct Z2CEcho
    {
        static constexpr PacketId kPacketId = PacketId::Z2CEcho;

        std::vector<std::byte> data{};

        SERIALIZE_FIELDS(data)
    };

    // 봇의 상태가 바뀌었다. 그 봇 둘레 Near + Far(+ 경계 너머 고스트 둘레)에 보낸다. 클라이언트는 이름표 옆에 "[오프라인] 사냥 중"처럼 그린다.
    struct Z2CBotStateNotify
    {
        static constexpr PacketId kPacketId = PacketId::Z2CBotStateNotify;
        static constexpr size_t kWireBytes = 10;   // 와이어 고정 크기(생성기 계산)

        UnitId unitId{};
        EBotKind botKind{};
        EBotState botState{};

        SERIALIZE_FIELDS(unitId, botKind, botState)
    };

    // Mail 요청의 결과는 고정 구조체가 아니라 Z2CTaskResult(UnitOfWork 태스크 스트림)로 돌아간다 -- 응답 구조체를 콘텐츠마다
    // 새로 만드는 대신, 클라이언트가 서버와 같은 태스크 목록을 그대로 적용하는 방식이다(task.yml 참고).
    struct Z2CEnterZoneNotify
    {
        static constexpr PacketId kPacketId = PacketId::Z2CEnterZoneNotify;
        static constexpr size_t kWireBytes = 12;   // 와이어 고정 크기(생성기 계산)

        // 로그인이 확정한 DB의 player_id(RUID). **재접속해도 같다.** 유닛 id 와 같아서, 클라이언트는
        // 이동·전투·시야·채팅 통지 중 자기 것을 이 값으로 가려낸다.
        PlayerId playerId{};
        ZoneId zoneId{};

        SERIALIZE_FIELDS(playerId, zoneId)
    };

    // 이동 통지. **존 틱마다, 받는 사람마다 한 통**: 그 틱에 위치가 확정된 유닛 중 받는 사람 시야 안의 것을 모은다.
    // 개수(uint16) + UnitMove 목록. 입력마다 보내지 않는다 -- 한 틱에 입력이 여러 번 와도 확정 위치는 하나이고,
    // 둘레가 몰리면 "움직인 사람 x 보는 사람" 통이 "보는 사람" 통으로 준다(Docs/send-batching.html).
    // **요청(C2ZMove)과 본문이 다르다** -- 받는 쪽은 "누가" 움직였는지 알아야 해서 유닛 id 가 붙는다. 플레이어의
    // 유닛 id 는 playerId 와 같고(입장 통지로 자기 것을 안다), 자기 이동 확인도 이 통지로 온다. 몬스터도 같다.
    struct Z2CMoveNotify
    {
        static constexpr PacketId kPacketId = PacketId::Z2CMoveNotify;
        // 한 통에 싣는 상한. 16바이트 x 256 = 4KB 로 프레임 본문 상한(1MB, limit.yml MaxFrameBodyBytes)과 릴레이 봉투 안에 들어간다.
        static constexpr size_t kMaxUnits = 256;

        std::vector<UnitMove> moves{};

        SERIALIZE_FIELDS(moves)
    };

    // 공격 한 번의 결과. 대상의 시야 Near(3x3)에 보내고, 죽인 한 방(targetHp 0)만 Far(5x5 테두리)까지 보낸다.
    // attackerAt·targetAt 은 서버가 사거리 판정(1단계)에 쓴 두 위치다. 클라이언트가 자기 화면의 위치와 나란히 그려
    // "서버는 어디서 맞았다고 봤나"를 확인한다(경계 너머 대상이면 targetAt 은 고스트 위치). 뒤에 붙여 옛 읽기도 앞 25바이트는 그대로다.
    // 둘레 통지(묶음)라 옛 존에서 맞은 것이 존 이동 뒤 새 존 입장 HP 보다 늦게 닿을 수 있다:
    // 받는 쪽은 target 이 나인데 zoneId 가 마지막 입장 통지의 존과 다르면 targetHp 를 내 HP 로 쓰지 않는다(Z2CHpNotify 와 같은 규칙).
    struct Z2CAttackNotify
    {
        static constexpr PacketId kPacketId = PacketId::Z2CAttackNotify;
        static constexpr size_t kWireBytes = 53;   // 와이어 고정 크기(생성기 계산)

        UnitId attacker{};
        UnitId target{};
        SkillId skill{};
        int32_t damage{};
        int32_t targetHp{};
        Position attackerAt{};
        Position targetAt{};
        // 판정한 존(대상이 있는 존). 고스트로 옆 존에 넘어가도 이 값은 그대로다
        ZoneId zoneId{};
        // 이 한 방으로 대상이 밀려나거나 끌려간 자리(skills.csv knockback). 밀리지 않았으면 targetAt 과 같다. 서버는 그 자리로 바로 옮기고 클라이언트가 미끄러지게 그린다
        Position knockTo{};

        SERIALIZE_FIELDS(attacker, target, skill, damage, targetHp, attackerAt, targetAt, zoneId, knockTo)
    };

    // 공격이 받아들여지지 않았다. 공격한 사람에게만 간다.
    struct Z2CAttackRejected
    {
        static constexpr PacketId kPacketId = PacketId::Z2CAttackRejected;
        static constexpr size_t kWireBytes = 10;   // 와이어 고정 크기(생성기 계산)

        UnitId target{};
        SkillId skill{};
        EAttackReject reason{};

        SERIALIZE_FIELDS(target, skill, reason)
    };

    // 시전·투사체 통지. 결과(피해)가 나기 **전에** 둘레에 "무엇이 오는가"를 알린다(Docs/combat-sync.html). 시전자 둘레 Near(3x3)에 보내고,
    // 시전자가 경계 띠 안이면 고스트 이벤트로 옆 존의 관찰자에게도 같은 범위로 간다. 결과는 따로 Z2CAttackNotify 로 온다.
    //   CastStart    durationMs = 시전 시간. aimAt = 시전 시작 때 정한 조준점(원 중심 또는 부채꼴·직선 방향의 대상 위치, 대상이 없으면 보는 방향으로 range 앞)
    //   Swing        공격 동작을 시작했다. durationMs = 첫 타격까지(skills.csv hit_times_ms 첫 값이 0 보다 클 때만). 타격마다 결과가 따로 온다
    //   CastCancel   시전이 취소됐다(움직임·죽음·존 이동). 판정하지 않는다. 동작 중(Swing 뒤) 쓰러지거나 존을 옮겨 남은 타격을 멈춰도 온다
    //   Launch       투사체가 떠났다. durationMs = 날아가는 시간(거리 / 속도). 닿는 틱에 판정한다
    //   EffectStart  자기 효과(반사 처치)가 켜졌다. 대상 0, durationMs = 지속(Docs/farming.html)
    struct Z2CSkillNotify
    {
        static constexpr PacketId kPacketId = PacketId::Z2CSkillNotify;
        static constexpr size_t kWireBytes = 38;   // 와이어 고정 크기(생성기 계산)

        UnitId caster{};
        // 대상 없는 기술(시전자 둘레 원)은 0
        UnitId target{};
        SkillId skill{};
        ESkillPhase phase{};
        int32_t durationMs{};
        Position casterAt{};
        Position aimAt{};

        SERIALIZE_FIELDS(caster, target, skill, phase, durationMs, casterAt, aimAt)
    };

    // 죽었던 유닛이 다시 일어났다. 몬스터는 처음 자리로 돌아가므로 좌표가 같이 온다.
    // 내 캐릭터면 내 좌표를 position 으로 바로 옮긴다: 쓰러지기 직전 보낸 이동은 서버가 지웠을 수 있고, 다음 이동은 여기서부터 잰다(Z2CMoveCorrect 와 같다).
    struct Z2CRespawnNotify
    {
        static constexpr PacketId kPacketId = PacketId::Z2CRespawnNotify;
        static constexpr size_t kWireBytes = 20;   // 와이어 고정 크기(생성기 계산)

        UnitId unitId{};
        Position position{};
        int32_t hp{};

        SERIALIZE_FIELDS(unitId, position, hp)
    };

    // 레벨이 올랐다. 오른 사람 둘레(Near + Far)와 경계 너머 고스트 둘레에 보낸다 -- 둘레는 머리 위 "Lv N"·HP 막대를 고치고,
    // 본인은 화면에 알린다. 본인의 경험치·레벨 숫자는 같은 일의 Z2CTaskResult(LevelUpdate 태스크)가 정답이다(이 통지는 둘레 표시용).
    // hp·maxHp 는 오른 뒤 값이다(최대 HP 가 늘고, 살아 있으면 가득 찬다 -- LevelModel 주석).
    struct Z2CLevelUpNotify
    {
        static constexpr PacketId kPacketId = PacketId::Z2CLevelUpNotify;
        static constexpr size_t kWireBytes = 17;   // 와이어 고정 크기(생성기 계산)

        UnitId unitId{};
        uint8_t level{};
        int32_t hp{};
        int32_t maxHp{};

        SERIALIZE_FIELDS(unitId, level, hp, maxHp)
    };

    // 이동이 거절됐다(MoveValidator). 거절된 사람에게만 간다. 서버 위치는 그대로이고, 받으면 내 캐릭터를 position 으로 바로 옮긴다(보간 없음).
    // position 은 서버가 마지막으로 받아들인 요청 좌표다 -- 다음 이동은 여기서부터 잰다.
    struct Z2CMoveCorrect
    {
        static constexpr PacketId kPacketId = PacketId::Z2CMoveCorrect;
        static constexpr size_t kWireBytes = 9;   // 와이어 고정 크기(생성기 계산)

        Position position{};
        EMoveReject reason{};

        SERIALIZE_FIELDS(position, reason)
    };

    // 입장 때 내 콘텐츠의 시작 상태. **존 입장 통지 바로 뒤에 한 번** 보내고, 그 뒤의 변경은 Z2CTaskResult 의 태스크로만 온다
    // (클라이언트는 이 값 위에 태스크를 그대로 적용한다). 존을 옮길 때마다 다시 오므로 받으면 통째로 덮는다.
    // 우편은 최신(mailId 큰 것)부터 프레임에 들어가는 만큼만 싣는다 -- 꽉 찬 우편(1180바이트)이면 888통 남짓이 한 통(1MB)의 끝이다(FitSnapshotMails).
    // totalMails 는 **존이 들고 있는** 우편 수(여기서 자르기 전)다. World 가 입장 패킷을 만들 때 이미 프레임에 맞춰 잘라 낸 오래된
    // 우편(FitMailsInFrame, 경고 로그)은 존에 오지 않으므로 이 수에도 들지 않는다 -- 클라이언트가 보이는 "못 받은 통 수"는 존이 한 통에
    // 못 실은 것만이다.
    struct Z2CPlayerSnapshot
    {
        static constexpr PacketId kPacketId = PacketId::Z2CPlayerSnapshot;

        // 레벨·경험치(맨 앞 5바이트). 로그인 결과(W2CLogin)에도 있지만 존을 옮길 때마다 여기서 다시 맞춘다
        LevelInfo level{};
        std::vector<CurrencyInfo> currencies{};
        std::vector<ItemInfo> items{};
        uint16_t totalMails{};
        std::vector<MailInfo> mails{};

        SERIALIZE_FIELDS(level, currencies, items, totalMails, mails)
    };

    // 시야에 들어온 유닛들. 개수(uint16) + UnitAppearInfo 목록. 입장 직후엔 둘레 전원이 한 통에 온다.
    struct Z2CUnitAppear
    {
        static constexpr PacketId kPacketId = PacketId::Z2CUnitAppear;
        // 한 통에 싣는 상한. 29바이트 x 256 = 7.4KB 로 프레임 본문 상한(1MB)과 릴레이 봉투 안에 들어간다(생성기 예산 검사, PacketFormatTest).
        // 더 많으면 보내는 쪽이 나눠 보낸다.
        static constexpr size_t kMaxUnits = 256;

        std::vector<UnitAppearInfo> units{};

        SERIALIZE_FIELDS(units)
    };

    // 시야에서 빠진 유닛 id 들. 개수(uint16) + UnitId 목록.
    struct Z2CUnitDisappear
    {
        static constexpr PacketId kPacketId = PacketId::Z2CUnitDisappear;
        // 8바이트 x 512 = 4KB
        static constexpr size_t kMaxUnits = 512;

        std::vector<UnitId> unitIds{};

        SERIALIZE_FIELDS(unitIds)
    };

    // 채팅 통지. 보낸 사람(playerId) + 길이 접두 문자열.
    struct Z2CChatNotify
    {
        static constexpr PacketId kPacketId = PacketId::Z2CChatNotify;

        PlayerId senderPlayerId{};
        std::string message{};

        SERIALIZE_FIELDS(senderPlayerId, message)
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
        std::vector<TaskRecord> tasks{};

        SERIALIZE_FIELDS(errorCode, requestPacketId, requestId, tasks)
    };

    // HP 가 전투 밖의 이유로 바뀌었다(자연 회복·물약, Docs/npc-shop.html). 그 사람 둘레(Near, 본인 포함)에 보낸다 -- 머리 위 HP 막대.
    // 피해는 Z2CAttackNotify 의 targetHp, 부활은 Z2CRespawnNotify 가 알린다.
    // 둘레 통지(묶음)라 같은 요청의 결과 패킷보다 늦게 닿을 수 있고, 옛 존 것이 존 이동 뒤 새 존 입장 HP 보다 늦게 닿을 수 있다:
    // 받는 쪽은 내 unitId 인데 zoneId 가 마지막 입장 통지의 존과 다르면 버린다.
    struct Z2CHpNotify
    {
        static constexpr PacketId kPacketId = PacketId::Z2CHpNotify;
        static constexpr size_t kWireBytes = 20;   // 와이어 고정 크기(생성기 계산)

        UnitId unitId{};
        int32_t hp{};
        int32_t maxHp{};
        // 보낸 존. 받는 쪽은 내 HP 통지가 마지막 입장 통지의 존과 다르면 버린다
        ZoneId zoneId{};

        SERIALIZE_FIELDS(unitId, hp, maxHp, zoneId)
    };

    // 내 MP. **본인에게만** 보낸다(둘레는 남의 MP 를 그리지 않는다): 입장 직후, 기술을 쓴 뒤, 자연 회복·물약·레벨 업 뒤.
    // maxMp 0 = 이 직업은 MP 를 쓰지 않는다(classes.csv max_mp).
    // 기술·물약(요청 처리 스레드 큐)과 자연 회복(틱)이 따로 보내 늦게 닿을 수 있어 seq 로 옛 값을 가린다.
    // seq 는 존의 Player 마다 0 부터 센다(되돌아온 입장은 같은 Player 라 이어서 센다). 받는 쪽은 입장 통지에서 다시 세고,
    // zoneId 가 마지막 입장 통지의 존과 다르면 옛 존 통지라 버린다(옛 존 큰 순번이 새 존 통지를 막지 않게).
    struct Z2CMpNotify
    {
        static constexpr PacketId kPacketId = PacketId::Z2CMpNotify;
        static constexpr size_t kWireBytes = 16;   // 와이어 고정 크기(생성기 계산)

        int32_t mp{};
        int32_t maxMp{};
        // 존 서버가 이 사람의 MP·최대 MP 를 바꿀 때마다 1 올린다. 받는 쪽은 입장 통지 뒤 같은 존에서 받은 가장 큰 값보다 작은 것을 버린다(넘침은 차이로 비교)
        uint32_t seq{};
        // 보낸 존. 받는 쪽은 마지막 입장 통지의 존과 다르면 버린다
        ZoneId zoneId{};

        SERIALIZE_FIELDS(mp, maxMp, seq, zoneId)
    };

    // 상점 NPC 에게서 산다(Docs/npc-shop.html). 서버가 NPC(같은 존·거리)·품목·개수·골드·가방 자리를 보고, 골드 차감과 아이템 추가를
    // 한 작업 단위로 한다. 바뀐 골드·가방은 Z2CTaskResult, 결말은 Z2CNpcShopBuyResult.
    struct C2ZNpcShopBuy
    {
        static constexpr PacketId kPacketId = PacketId::C2ZNpcShopBuy;
        static constexpr size_t kWireBytes = 8;   // 와이어 고정 크기(생성기 계산)

        // npcs.csv id
        uint16_t npcId{};
        // items.csv id
        uint16_t templateId{};
        // 1 ~ Common::kMaxShopBuyCount
        int32_t count{};

        SERIALIZE_FIELDS(npcId, templateId, count)
    };

    // 가방의 묶음 하나에서 count 개를 판다(가진 수까지, 다 팔면 묶음이 지워진다 -- ItemDel). 값은 items.csv sell_price x count.
    struct C2ZNpcShopSell
    {
        static constexpr PacketId kPacketId = PacketId::C2ZNpcShopSell;
        static constexpr size_t kWireBytes = 12;   // 와이어 고정 크기(생성기 계산)

        ItemId itemId{};
        int32_t count{};

        SERIALIZE_FIELDS(itemId, count)
    };

    // 가방의 물약 하나를 먹는다(묶음에서 1개, 마지막이면 묶음 삭제). 찬 HP·MP 는 Z2CHpNotify·Z2CMpNotify
    struct C2ZItemUse
    {
        static constexpr PacketId kPacketId = PacketId::C2ZItemUse;
        static constexpr size_t kWireBytes = 8;   // 와이어 고정 크기(생성기 계산)

        ItemId itemId{};

        SERIALIZE_FIELDS(itemId)
    };

    // C2ZNpcShopBuy 의 결말(성공 0 또는 EErrorCode). 산 사람에게만. 같은 요청의 Z2CTaskResult 뒤에 온다
    struct Z2CNpcShopBuyResult
    {
        static constexpr PacketId kPacketId = PacketId::Z2CNpcShopBuyResult;
        static constexpr size_t kWireBytes = 12;   // 와이어 고정 크기(생성기 계산)

        int32_t errorCode{};
        uint16_t npcId{};
        uint16_t templateId{};
        int32_t count{};

        SERIALIZE_FIELDS(errorCode, npcId, templateId, count)
    };

    // C2ZNpcShopSell 의 결말. gold = 받은 골드(실패면 0)
    struct Z2CNpcShopSellResult
    {
        static constexpr PacketId kPacketId = PacketId::Z2CNpcShopSellResult;
        static constexpr size_t kWireBytes = 24;   // 와이어 고정 크기(생성기 계산)

        int32_t errorCode{};
        ItemId itemId{};
        int32_t count{};
        int64_t gold{};

        SERIALIZE_FIELDS(errorCode, itemId, count, gold)
    };

    // C2ZItemUse 의 결말. templateId = 먹은 아이템(실패면 0)
    struct Z2CItemUseResult
    {
        static constexpr PacketId kPacketId = PacketId::Z2CItemUseResult;
        static constexpr size_t kWireBytes = 14;   // 와이어 고정 크기(생성기 계산)

        int32_t errorCode{};
        ItemId itemId{};
        uint16_t templateId{};

        SERIALIZE_FIELDS(errorCode, itemId, templateId)
    };

    // Shared/Schema/client-zone.yml 패킷 하나를 풀어 visitor(패킷&)로 부른다. visitor 가 받지 않는 패킷·이 파일에 없는 id 는 NotHandled, 풀기 실패는 Malformed.
    template <typename TVisitor>
    [[nodiscard]] Core::EPacketVisit VisitClientZonePacket(const PacketId id, const std::span<const std::byte> payload, TVisitor&& visitor)
    {
        switch (id)
        {
        case PacketId::C2ZEcho: return Core::VisitPacketAs<C2ZEcho>(payload, visitor);
        case PacketId::C2ZChat: return Core::VisitPacketAs<C2ZChat>(payload, visitor);
        case PacketId::C2ZMove: return Core::VisitPacketAs<C2ZMove>(payload, visitor);
        case PacketId::C2ZDodge: return Core::VisitPacketAs<C2ZDodge>(payload, visitor);
        case PacketId::C2ZMailAdd: return Core::VisitPacketAs<C2ZMailAdd>(payload, visitor);
        case PacketId::C2ZMailDel: return Core::VisitPacketAs<C2ZMailDel>(payload, visitor);
        case PacketId::C2ZMailBuy: return Core::VisitPacketAs<C2ZMailBuy>(payload, visitor);
        case PacketId::C2ZAttack: return Core::VisitPacketAs<C2ZAttack>(payload, visitor);
        case PacketId::C2ZBotState: return Core::VisitPacketAs<C2ZBotState>(payload, visitor);
        case PacketId::C2ZPickup: return Core::VisitPacketAs<C2ZPickup>(payload, visitor);
        case PacketId::Z2CEcho: return Core::VisitPacketAs<Z2CEcho>(payload, visitor);
        case PacketId::Z2CBotStateNotify: return Core::VisitPacketAs<Z2CBotStateNotify>(payload, visitor);
        case PacketId::Z2CEnterZoneNotify: return Core::VisitPacketAs<Z2CEnterZoneNotify>(payload, visitor);
        case PacketId::Z2CMoveNotify: return Core::VisitPacketAs<Z2CMoveNotify>(payload, visitor);
        case PacketId::Z2CAttackNotify: return Core::VisitPacketAs<Z2CAttackNotify>(payload, visitor);
        case PacketId::Z2CAttackRejected: return Core::VisitPacketAs<Z2CAttackRejected>(payload, visitor);
        case PacketId::Z2CSkillNotify: return Core::VisitPacketAs<Z2CSkillNotify>(payload, visitor);
        case PacketId::Z2CRespawnNotify: return Core::VisitPacketAs<Z2CRespawnNotify>(payload, visitor);
        case PacketId::Z2CLevelUpNotify: return Core::VisitPacketAs<Z2CLevelUpNotify>(payload, visitor);
        case PacketId::Z2CMoveCorrect: return Core::VisitPacketAs<Z2CMoveCorrect>(payload, visitor);
        case PacketId::Z2CPlayerSnapshot: return Core::VisitPacketAs<Z2CPlayerSnapshot>(payload, visitor);
        case PacketId::Z2CUnitAppear: return Core::VisitPacketAs<Z2CUnitAppear>(payload, visitor);
        case PacketId::Z2CUnitDisappear: return Core::VisitPacketAs<Z2CUnitDisappear>(payload, visitor);
        case PacketId::Z2CChatNotify: return Core::VisitPacketAs<Z2CChatNotify>(payload, visitor);
        case PacketId::Z2CTaskResult: return Core::VisitPacketAs<Z2CTaskResult>(payload, visitor);
        case PacketId::Z2CHpNotify: return Core::VisitPacketAs<Z2CHpNotify>(payload, visitor);
        case PacketId::Z2CMpNotify: return Core::VisitPacketAs<Z2CMpNotify>(payload, visitor);
        case PacketId::C2ZNpcShopBuy: return Core::VisitPacketAs<C2ZNpcShopBuy>(payload, visitor);
        case PacketId::C2ZNpcShopSell: return Core::VisitPacketAs<C2ZNpcShopSell>(payload, visitor);
        case PacketId::C2ZItemUse: return Core::VisitPacketAs<C2ZItemUse>(payload, visitor);
        case PacketId::Z2CNpcShopBuyResult: return Core::VisitPacketAs<Z2CNpcShopBuyResult>(payload, visitor);
        case PacketId::Z2CNpcShopSellResult: return Core::VisitPacketAs<Z2CNpcShopSellResult>(payload, visitor);
        case PacketId::Z2CItemUseResult: return Core::VisitPacketAs<Z2CItemUseResult>(payload, visitor);
        default: return Core::EPacketVisit::NotHandled;
        }
    }
}
