// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/error.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
#pragma once

#include <cstdint>

namespace Common
{
    // 콘텐츠 처리 결과 코드. Zone 이 판정해서 UnitOfWork 에 싣고, 클라이언트가 요청 실패를 표시하는 데 쓴다.
    //
    // Core(Src/Server/Core/Src/Base/CoreErrorCode.h)에 두지 않는 이유: Core 는 콘텐츠를 모르는 정적 라이브러리라, 메일/인벤 에러가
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
        // 변경 결과(태스크)를 바이트로 만들지 못했다(길이·개수 상한 초과, 바꾼 것은 되돌렸다)
        TaskWriteFailed = 3,
        // 성공으로 정한 뒤 보내기 전에 실패했다(존 메모리만 바뀌고 World·클라이언트에는 태스크가 가지 않았다, Zone Error 로그). 저장하지 않는 값의 통지(물약으로 찬 HP·MP)는 그래도 나간다
        TaskSendFailed = 4,

        // ---- Mail (100 ~ 199) ----
        // 대상 mailId 가 우편함에 없음
        MailNotFound = 100,
        // 배정하려는 mailId 가 이미 우편함에 있음(id 발급 버그 신호)
        MailAlreadyExists = 101,
        // 우편함이 상한(zone.cfg mail.max_count)에 도달함
        MailBoxFull = 103,
        // 제목/본문이 상한을 넘음(info.yml MailInfo 의 max -- DB 컬럼과 짝)
        MailTextTooLong = 104,
        // 유효 기간이 [mail.duration_min_sec, mail.duration_max_sec](zone.cfg) 밖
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
        // 더하면 재화가 int64 상한을 넘는다. 아무것도 안 바뀐다
        CurrencyOverflow = 203,

        // ---- Login (300 ~ 399) ----
        // **그 이름이 없는 것은 실패가 아니다** -- 그 자리에서 만들고 성공으로 돌려준다(Src/Server/Sql/players.sql 의 usp_players_upsert 가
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
        // 오프라인 봇 로그인의 토큰이 없거나 틀렸거나 이미 썼거나 시간이 지났다(C2WOfflineLogin)
        LoginOfflineTokenInvalid = 308,

        // ---- Item (400 ~ 499) ----
        // 새 묶음을 만들 칸이 없다(Common::kMaxBagSlots)
        BagFull = 400,
        // 그 itemId 묶음이 가방에 없다
        ItemNotFound = 401,
        // 알 수 없는 아이템 종류(None 포함)
        UnknownItemType = 402,
        // 개수가 1보다 작거나 상한(살 때 Common::kMaxShopBuyCount, 팔 때 가진 수)을 넘는다
        InvalidItemCount = 403,
        // 먹을 수 없는 아이템이다(물약만, items.csv item_type)
        ItemNotUsable = 404,
        // 쓰러진 사람은 물약을 먹지 못한다
        ItemUserDead = 405,
        // 상점이 사지 않는 아이템이다(items.csv sell_price 0)
        ItemNotSellable = 406,
        // 먹어도 하나도 차지 않는다(HP 물약에 HP 가득, MP 물약에 MP 가득). 물약은 줄지 않는다
        ItemNoEffect = 407,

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

        // ---- Offline (700 ~ 799) ----
        // 존 안에 들어와 있지 않다(로그인 전·퇴장 중·끊기 요청 뒤)
        OfflineNotInZone = 700,
        // BotServer 가 World 에 붙어 있지 않다
        OfflineBotServerDown = 701,
        // 경로 지점이 없거나 상한보다 많거나 좌표가 유한하지 않거나 어느 존에도 없다
        OfflineInvalidPath = 702,
        // 기술 번호가 0 이거나 그 직업의 기술이 아니다(classes.csv skills 열)
        OfflineInvalidSkill = 703,
        // 이 접속이 이미 서버 봇이다(봇이 다시 오프라인을 걸 수 없다)
        OfflineAlreadyBot = 704,
        // 앞서 보낸 시작의 토큰이 아직 쓰이지 않았다(봇이 들어오거나 토큰 유효 시간이 지난 뒤 다시)
        OfflineAlreadyStarted = 705,

        // ---- Npc (800 ~ 899) ----
        // 그 번호의 상점 NPC 가 이 존에 없다(npcs.csv, role shop)
        NpcNotFound = 800,
        // 상점 NPC 와의 거리가 Common::kNpcShopRange 밖이다
        NpcTooFar = 801,
        // 그 NPC 가 팔지 않는 아이템이다(npc_shop_items.csv)
        ShopItemNotSold = 802,

        // 예약(쓰지 않는 값, 재사용 금지): 102
    };
}

// `Common::` 없이 바로 쓰기 위한 전역 노출. enum class 라 열거자는 여전히 타입 이름으로 한정한다.
using Common::EErrorCode;
