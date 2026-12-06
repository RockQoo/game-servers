// 자동 생성 — 고치지 말 것, 원본: Schema/enum.yml
// 고칠 때는 원본 yml 을 고치고 scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
#pragma once

#include <cstdint>

namespace Common
{
    // Core::PacketHeader::id 에 실리는 애플리케이션 수준 패킷 타입 id 전체.
    //
    // 이름 앞 3글자는 예외 없이 "보내는 노드 2 받는 노드"다(C=클라, W=World, G=Gateway, Z=Zone). 기준은 논리적 주체가 아니라
    // **실제로 그 패킷을 소켓에 쓰는 프로세스**다 -- G2WClientConnected 는 클라이언트 접속을 알리는 내용이지만 보내는 건
    // GatewayServer 프로세스이므로 C2W 가 아니라 G2W 다.
    //
    // 방향마다 1000 단위로 대역을 잘라 쓴다. Header 에는 id 하나뿐이라 헤더만 봐서는 어느 링크에서 온 값인지 알 수 없는데,
    // 대역이 겹치지 않으면 값 하나로 판정된다 -- 잘못 흘러든 패킷이 다른 뜻으로 조용히 해석되는 대신 미등록 id 로 즉시 튕긴다.
    // 대역 안에서는 "대역 시작 + 1"부터 세고, 지운 패킷의 번호는 재사용하지 않는다(reserved).
    // C# 에는 클라이언트가 보거나 보내는 대역(C2Z·Z2C·C2W·W2C)만 만든다. 서버 내부 링크 대역은 Gateway 가 벗겨서 넘긴다.
    enum class PacketId : uint16_t
    {
        // ---- C2Z (1 ~ 999) ----
        // 클라이언트 -> Zone
        // 상태 확인용. 공유 상태가 없어 Zone 의 LB 스레드가 즉시 되돌려준다
        C2ZEcho = 1,
        // 길이 접두 문자열
        C2ZChat = 2,
        // Position. 존 BASIC 레인이 요청만 기록하고 TICK 이 확정한다
        C2ZMove = 3,
        // title/body/durationSec, Core::UnitOfWork 경유
        C2ZMailAdd = 4,
        // mailId, Core::UnitOfWork 경유
        C2ZMailDel = 5,
        // title/body/durationSec/price. 우편 지급 + 골드 차감을 한 트랜잭션으로 처리한다
        // -- 뒤(골드)에서 실패하면 앞(우편)이 역순으로 되돌아간다
        C2ZMailBuy = 6,
        // 대상 unitId + 기술 번호(skills.csv id). 사거리·쿨다운·생존은 서버가 판정한다
        C2ZAttack = 7,
        // 룻 unitId. 거리·먼저 주운 사람은 서버가 판정하고 결과는 Z2CTaskResult(재화·아이템 태스크)
        C2ZPickup = 8,

        // ---- Z2C (1000 ~ 1999) ----
        // Zone -> 클라이언트
        // C2ZEcho 의 응답. 본문은 받은 것 그대로
        Z2CEcho = 1001,
        // sessionId + 메시지. 존 내부 브로드캐스트
        Z2CChatNotify = 1002,
        // [unitId + Position] 목록. 존 틱마다 받는 사람별로 시야 안 이동을 한 통에
        Z2CMoveNotify = 1003,
        // 존 배정(신규 입장 또는 핸드오프 전입) 통지
        Z2CEnterZoneNotify = 1004,
        // errorCode(4) + requestPacketId(2) + UnitOfWork 태스크 스트림. 성공하면 클라이언트가 그 태스크를 자기 메모리에 그대로
        // 적용해 서버와 동기화하고, 실패하면 스트림 없이 에러만 온다. requestPacketId=0 은 요청 없이 서버가 만든 변경(메일 만료 등)
        Z2CTaskResult = 1007,
        // 시야에 들어온 유닛 목록(id, 종류, 모양, 좌표, HP, 최대 HP, 레벨 -- 유닛마다 27바이트). 입장 직후엔 둘레 전원
        Z2CUnitAppear = 1008,
        // 시야에서 빠진 유닛 id 목록
        Z2CUnitDisappear = 1009,
        // 공격자, 대상, 기술, 피해, 남은 HP. 대상 둘레 + 때린 플레이어 본인(목록에 없으면 더함, 한 통)에 보낸다(HP 0 = 죽음)
        Z2CAttackNotify = 1010,
        // 공격 거절 이유. 공격한 사람에게만
        Z2CAttackRejected = 1011,
        // 부활(좌표, HP). 부활한 유닛 둘레에 보낸다
        Z2CRespawnNotify = 1012,
        // 입장 때 내 재화·가방·우편(최신부터, 프레임에 맞게 자름). 그 뒤 변경은 Z2CTaskResult
        Z2CPlayerSnapshot = 1013,
        // 시전 시작·취소, 투사체 출발(결과보다 먼저). 시전자 둘레 Near + 경계 너머 고스트 둘레
        Z2CSkillNotify = 1014,
        // 레벨이 올랐다(unitId, 레벨, HP, 최대 HP). 오른 사람 둘레 Near + Far + 경계 너머 고스트 둘레
        Z2CLevelUpNotify = 1015,

        // ---- C2W (2000 ~ 2999) ----
        // 클라이언트 -> World. **이 대역만 World 가 끝점이다.** Gateway 는 여전히 내용을 모르는 릴레이지만, World 는
        // 봉투 안의 id 가 이 대역이면 존으로 넘기지 않고 직접 처리한다(BasicProcessor::HandleFromClient -> LoginProcessor)
        // playerName + password(둘 다 길이 접두). 계정이 없으면 그 자리에서 만든다
        C2WLogin = 2001,

        // ---- W2C (3000 ~ 3999) ----
        // World -> 클라이언트
        // C2WLogin 의 결과. errorCode(4) + playerId(8) + playerName(길이 접두) + 직업(1) + LevelInfo(레벨 1 + 경험치 4).
        // 실패면 playerId=0 + 빈 이름 + 직업 None + 레벨 1·경험치 0. 성공이면 곧이어 존 입장이 진행된다
        W2CLogin = 3002,

        // ---- G2W (4000 ~ 4999) ----
        // Gateway -> World
        // 클라이언트 accept 직후. G2WRelay 봉투 안에 실린다(본문 없음)
        G2WClientConnected = 4001,
        // 클라이언트 접속 종료. G2WRelay 봉투 안에 실린다(본문 없음)
        G2WClientDisconnected = 4002,
        // RelayEnvelope + 안쪽 패킷(클라이언트 원본 또는 위 접속 알림)
        G2WRelay = 4003,

        // ---- W2G (5000 ~ 5999) ----
        // World -> Gateway
        // RelayEnvelope + 클라이언트에게 보낼 원본 패킷 그대로
        W2GRelay = 5001,

        // ---- W2Z (6000 ~ 6999) ----
        // World -> Zone
        // 플레이어를 이 존에 입장(신규 배정 또는 핸드오프 전입)시킴. W2ZPlayerStream 안
        W2ZEnterZone = 6001,
        // 접속 종료로 이 존에서 플레이어를 제거하라는 지시. W2ZPlayerStream 안
        W2ZLeaveZone = 6002,
        // RelayEnvelope + 클라이언트 원본 패킷 그대로
        W2ZRelay = 6003,
        // PlayerStreamEnvelope + 안쪽 패킷(클라이언트 원본 C2Z 또는 위 W2Z).
        // W2ZRelay 와 달리 playerId 가 봉투에 실린다
        W2ZPlayerStream = 6004,
        // 옆 존 경계 띠의 유닛 상태와 전투 통지(고스트). 받을 존 근처 것만 골라 넘긴다
        W2ZGhostSync = 6005,

        // ---- Z2W (7000 ~ 7999) ----
        // Zone -> World
        // Zone 접속 직후, 이 Zone 이 담당하는 x구간을 알림
        Z2WZoneRegister = 7001,
        // RelayEnvelope + 클라이언트에게 보낼 원본 패킷 그대로
        Z2WRelay = 7002,
        // 존 경계를 넘는 이동. Zone 이 로컬 상태를 먼저 지우고 요청한다. Z2WPlayerStream 안
        Z2WZoneTransfer = 7003,
        // Mail 등 변경 이벤트 묶음(Core::UnitOfWork 가 직렬화). Z2WPlayerStream 안
        Z2WUnitOfWorkStream = 7004,
        // W2ZLeaveZone 처리 끝. 이 사람의 변경 스트림은 전부 이보다 먼저 나갔다. Z2WPlayerStream 안
        Z2WLeaveZoneDone = 7005,
        // PlayerStreamEnvelope + 안쪽 패킷(위 Z2W, 또는 존 이동이 시작돼 처리하지 못하고 되돌린 클라이언트 원본 C2Z
        // -- World 가 지금 존으로 다시 넣는다)
        Z2WPlayerStream = 7007,
        // 이 존 경계 띠의 유닛 상태와 전투 통지. 틱마다 한 벌(고스트, ZoneLinkPackets.h)
        Z2WGhostSync = 7008,

        // 예약(쓰지 않는 값, 재사용 금지): 1005, 1006, 3001, 7006
    };

    // 콘텐츠 처리 결과 코드. Zone 이 판정해서 UnitOfWork 에 싣고, 클라이언트가 요청 실패를 표시하는 데 쓴다.
    //
    // Core(Server/Core/Src/Base/CoreErrorCode.h)에 두지 않는 이유: Core 는 콘텐츠를 모르는 정적 라이브러리라, 메일/인벤 에러가
    // 하나 늘 때마다 Core.lib 과 그걸 참조하는 실행 파일 전부가 다시 빌드된다. 프레이밍/프로토콜 위반은 Core::ECoreErrorCode 다.
    //
    // 콘텐츠별로 100 단위 대역을 쓴다 -- 로그에 숫자만 남아도 어느 콘텐츠의 실패인지 바로 알 수 있다.
    // 대역 안에서는 "대역 시작"부터 세고, 지운 값은 재사용하지 않는다.
    enum class EErrorCode : int32_t
    {
        Success = 0,

        // ---- 공통 (1 ~ 99) ----
        // 패킷 본문 파싱 실패 / 필수 필드 누락
        InvalidPayload = 1,
        // 처리 중 예외로 중단됐다(바꾼 것은 되돌렸다)
        RequestAborted = 2,

        // ---- Mail (100 ~ 199) ----
        // 대상 mailId 가 우편함에 없음
        MailNotFound = 100,
        // 배정하려는 mailId 가 이미 우편함에 있음(id 발급 버그 신호)
        MailAlreadyExists = 101,
        // 이 세션의 우편함 자체가 없음(입장 처리 누락 신호)
        MailBoxNotFound = 102,
        // 우편함이 상한(Common::kMaxMailCount)에 도달함
        MailBoxFull = 103,
        // 제목/본문이 상한을 넘음(ContentLimit.h -- DB 컬럼과 짝)
        MailTextTooLong = 104,
        // 유효 기간이 [kMinMailDurationSec, kMaxMailDurationSec] 밖
        MailInvalidDuration = 105,
        // 요청 가격이 서버가 정한 우편 가격과 다름
        MailPriceMismatch = 106,
        // 제목/본문이 올바른 UTF-8 이 아님(DB 에 저장하면 다른 값이 된다)
        MailInvalidText = 107,

        // ---- Currency (200 ~ 299) ----
        // 잔액 부족. 부분 차감을 하지 않으므로 아무것도 안 바뀐다
        NotEnoughCurrency = 200,
        // 알 수 없는 재화 종류(None 포함)
        UnknownCurrencyType = 201,
        // 증감량이 음수(증가/감소를 한 함수로 섞지 않는다)
        InvalidCurrencyAmount = 202,

        // ---- Login (300 ~ 399) ----
        // **그 이름이 없는 것은 실패가 아니다** -- 그 자리에서 만들고 성공으로 돌려준다(Sql/players.sql 의 usp_players_upsert 가
        // 자동 생성 경로다). 그래서 "없는 플레이어"에 해당하는 코드가 여기 없고, 있어서도 안 된다. 다만 만들려면 직업이 있어야 해서,
        // 요청에 직업이 없으면 LoginClassRequired 로 "골라서 다시 보내라"를 돌려준다(아무것도 만들지 않았다).
        // 아이디/비밀번호가 비었거나 길이 제한을 넘음
        LoginInvalidInput = 300,
        // 그 이름은 있는데 비밀번호가 다름
        LoginWrongPassword = 301,
        // DB 조회/생성이 실패했다(재시도하면 될 수 있다)
        LoginDbFailure = 302,
        // 이미 로그인한 연결이 또 보냄
        LoginAlreadyAuthenticated = 303,
        // 인증은 됐는데 입장시킬 존이 아직 World 에 붙지 않음
        LoginNoZoneAvailable = 304,
        // 같은 연결의 앞선 로그인이 아직 DB 를 다녀오는 중
        LoginInProgress = 305,
        // 같은 계정의 앞선 접속이 아직 퇴장 중(잠시 뒤 다시 보낸다)
        LoginPreviousSessionClosing = 306,
        // 그 이름이 없어 새로 만든다 -- 직업을 골라 같은 요청을 직업과 함께 다시 보낸다
        LoginClassRequired = 307,

        // ---- Item (400 ~ 499) ----
        // 새 묶음을 만들 칸이 없다(Common::kMaxBagSlots)
        BagFull = 400,
        // 그 itemId 묶음이 가방에 없다
        ItemNotFound = 401,
        // 알 수 없는 아이템 종류(None 포함)
        UnknownItemType = 402,
        // 개수가 1보다 작다
        InvalidItemCount = 403,

        // ---- Loot (500 ~ 599) ----
        // 그 unitId 의 룻이 이 존에 없다(이미 사라졌거나 룻이 아니다)
        LootNotFound = 500,
        // 줍는 거리(Common::kPickupRange) 밖
        LootTooFar = 501,
        // 다른 사람이 먼저 주웠다(또는 막 사라지는 중)
        LootAlreadyTaken = 502,
        // 존을 옮기는 중이라 줍지 않았다(룻은 그대로 남는다)
        ZoneTransferInProgress = 503,
        // 죽은 사람은 줍지 못한다(부활한 뒤 다시)
        LootPickerDead = 504,

        // ---- Level (600 ~ 699) ----
        // 경험치 증가량이 음수(LevelModel::AddExp -- 경험치를 깎는 길은 없다)
        InvalidExpAmount = 600,
    };

    // UnitOfWork 태스크 하나를 가리키는 **평면 값**(와이어에 그대로 실린다). 상위 8비트 = 콘텐츠 카테고리(ETaskCategory),
    // 하위 8비트 = 그 안의 세부 동작(EMailTask 등). 카테고리·세부 동작 enum 과 MakeTaskKind 는 Server/Common/Src/TaskKind.h 에
    // 있고, 거기 static_assert 가 아래 값이 MakeTaskKind(카테고리, 세부 동작)과 같은지 본다.
    // C# 은 TaskKinds 의 ushort 상수다(본문 해석 함수는 Protocol.cs 의 TaskKinds).
    enum class ETaskType : uint16_t
    {
        None = 0x0000,
        // 우편 추가(Mail, Added)
        MailAdd = 0x0101,
        // 우편 삭제(Mail, Removed)
        MailDel = 0x0102,
        // 재화 갱신(Currency, Updated)
        CurrencyUpdate = 0x0201,
        // 새 묶음(Item, Added) -- itemId 는 묶음이 처음 생길 때만 발급한다
        ItemAdd = 0x0301,
        // 묶음 개수 변경(Item, CountChanged)
        ItemCount = 0x0302,
        // 레벨·경험치 갱신(Level, Updated)
        LevelUpdate = 0x0401,
    };

    // 재화 종류. Zone 이 판정하고 World 가 DB 에 반영하고 클라이언트가 화면에 표시하는, 세 쪽이 공유하는 계약이다.
    // 0 은 "종류 없음/미지정" 예약값이다 -- 기본값으로 초기화된 값이 실수로 골드를 가리키는 것보다, 알 수 없는 종류로 즉시
    // 거부되는 게 낫다(zoneId 를 1부터 세는 것과 같은 판단).
    enum class ECurrencyType : uint8_t
    {
        None = 0,
        Gold = 1,
    };

    // 아이템 종류. 지금은 몬스터가 떨어뜨리는 재료뿐이고 전부 겹쳐 쌓인다(스택형).
    // 0 은 재화와 같은 이유로 "종류 없음" 예약값이다 -- 룻의 모양(variant) 0 은 골드를 뜻한다.
    enum class EItemType : uint16_t
    {
        None = 0,
        // 어느 몬스터가 무엇을 떨어뜨리는지는 Data/monsters.csv 의 drop_item 열
        Feather = 1,
        Fur = 2,
        Claw = 3,
    };

    // 직업. 값은 와이어(C2WLogin·W2CLogin·W2ZEnterZone, 플레이어 출현의 variant)와 DB(players.class_id)에 실린다.
    // 수치는 Data/classes.csv 에 있다. 직업을 늘릴 때 같이 고칠 곳은 Server/Common/Src/CharacterClass.h 맨 위.
    enum class ECharacterClass : uint8_t
    {
        // 와이어에서 "고르지 않았다"(로그인 요청) / 예약값. DB 에는 들어가지 않는다
        None = 0,
        // 기사: HP 높고 근접
        Knight = 1,
        // 마법사: HP 낮고 사거리 김
        Mage = 2,
    };

    // 와이어에 실리는 유닛 종류(Z2CUnitAppear). Zone 의 Unit::EType 과 값이 같다.
    enum class EUnitKind : uint8_t
    {
        Player = 0,
        Monster = 1,
        // 바닥에 떨어진 골드·아이템. 주우면(또는 시간이 지나면) 사라진다
        Loot = 2,
    };

    // 범위 모양. 한 대상(Single)은 고른 대상 하나, 나머지는 모양 안의 대상 여럿(CombatResolver::RequestArea).
    //   Circle  중심에서 반지름 size 안. 중심은 origin(시전자 자신 또는 시전 시작 때의 대상 위치)
    //   Fan     시전자에서 대상 쪽으로 반지름 size, 전체 각 angleDeg 의 부채꼴
    //   Line    시전자에서 대상 쪽으로 길이 size, 폭 width 의 직사각형
    //   Self    시전자 자신에게 거는 효과(effect). 대상·범위·피해가 없다(반사 처치 -- Docs/farming.html)
    enum class ESkillShape : uint8_t
    {
        Single = 0,
        Circle = 1,
        Fan = 2,
        Line = 3,
        Self = 4,
    };

    // 자기 효과 기술(Self)이 거는 효과. 지속 시간은 SkillSpec::durationMs.
    enum class ESkillEffect : uint8_t
    {
        // 효과 없음(피해 기술)
        None = 0,
        // 켜져 있는 동안 나를 때린 이 존의 몬스터는 그 즉시 죽고 처치자는 나다. 그 한 방의 피해는 받지 않는다
        ReflectKill = 1,
    };

    // 원의 중심. 부채꼴·직선은 늘 시전자(Self)에서 대상 쪽이다. 클라이언트는 bool(OriginTarget)로 든다.
    enum class ESkillOrigin : uint8_t
    {
        // 시전자 둘레. 대상이 없어도 쓴다(보스 광역)
        Self = 0,
        // 시전 시작 때 대상이 서 있던 자리(그 뒤 대상이 움직여도 중심은 그대로 -- 피할 수 있다)
        Target = 1,
    };

    // 공격 거절 이유(Z2CAttackRejected). 0 은 쓰지 않는다.
    enum class EAttackReject : uint8_t
    {
        // 모르는 기술이거나 그 직업의 기술이 아니다(기사가 마법사 기술을 보냄 등)
        UnknownSkill = 1,
        AttackerDead = 2,
        // 이 존에 없거나 자기 자신
        NoTarget = 3,
        TargetDead = 4,
        OutOfRange = 5,
        Cooldown = 6,
        // 다른 기술을 시전하는 중이다
        Casting = 7,

        // 예약(쓰지 않는 값, 재사용 금지): 0
    };

    // 시전·투사체 통지(Z2CSkillNotify)의 단계. 결과(피해)는 따로 Z2CAttackNotify 로 온다.
    enum class ESkillPhase : uint8_t
    {
        // 시전을 시작했다. durationMs = 시전 시간. 끝나면 판정한다(취소되지 않으면)
        CastStart = 0,
        // 시전이 취소됐다(움직임·죽음·존 이동). 판정하지 않는다
        CastCancel = 1,
        // 투사체가 떠났다. durationMs = 날아가는 시간. 닿을 때 판정한다
        Launch = 2,
        // 자기 효과(Self 기술)가 켜졌다. durationMs = 지속 시간. 끄는 통지는 없다(시간이 지나거나 존을 옮기면 꺼진다)
        EffectStart = 3,
    };
}

// `Common::` 없이 바로 쓰기 위한 전역 노출. enum class 라 열거자는 여전히 타입 이름으로 한정한다.
using Common::PacketId;
using Common::EErrorCode;
using Common::ECurrencyType;
using Common::EItemType;
