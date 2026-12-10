// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/error.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
namespace GameClient.Net;

/// <summary>
/// 콘텐츠 처리 결과 코드. Zone 이 판정해서 UnitOfWork 에 싣고, 클라이언트가 요청 실패를 표시하는 데 쓴다.
///
/// Core(Src/Server/Core/Src/Base/CoreErrorCode.h)에 두지 않는 이유: Core 는 콘텐츠를 모르는 정적 라이브러리라, 메일/인벤 에러가
/// 하나 늘 때마다 Core.lib 과 그걸 참조하는 실행 파일 전부가 다시 빌드된다. 프레이밍/프로토콜 위반은 Core::ECoreErrorCode 다.
///
/// 콘텐츠별로 100 단위 대역을 쓴다 -- 로그에 숫자만 남아도 어느 콘텐츠의 실패인지 바로 알 수 있다.
/// 대역 안에서는 "대역 시작"부터 세고, 지운 값은 재사용하지 않는다.
/// </summary>
public enum ErrorCode : int
{
    Success = 0,

    // ---- 공통 (1 ~ 99) ----
    /// <summary>패킷 본문 파싱 실패 / 필수 필드 누락</summary>
    InvalidPayload = 1,
    /// <summary>처리 중 예외로 중단됐다(바꾼 것은 되돌렸다)</summary>
    RequestAborted = 2,
    /// <summary>변경 결과(태스크)를 바이트로 만들지 못했다(길이·개수 상한 초과, 바꾼 것은 되돌렸다)</summary>
    TaskWriteFailed = 3,
    /// <summary>성공으로 정한 뒤 보내기 전에 실패했다(존 메모리만 바뀌고 World·클라이언트에는 태스크가 가지 않았다, Zone Error 로그). 저장하지 않는 값의 통지(물약으로 찬 HP·MP)는 그래도 나간다</summary>
    TaskSendFailed = 4,

    // ---- Mail (100 ~ 199) ----
    /// <summary>대상 mailId 가 우편함에 없음</summary>
    MailNotFound = 100,
    /// <summary>배정하려는 mailId 가 이미 우편함에 있음(id 발급 버그 신호)</summary>
    MailAlreadyExists = 101,
    /// <summary>우편함이 상한(zone.cfg mail.max_count)에 도달함</summary>
    MailBoxFull = 103,
    /// <summary>제목/본문이 상한을 넘음(info.yml MailInfo 의 max -- DB 컬럼과 짝)</summary>
    MailTextTooLong = 104,
    /// <summary>유효 기간이 [mail.duration_min_sec, mail.duration_max_sec](zone.cfg) 밖</summary>
    MailInvalidDuration = 105,
    /// <summary>요청 가격이 서버가 정한 우편 가격과 다름</summary>
    MailPriceMismatch = 106,
    /// <summary>제목/본문이 올바른 UTF-8 이 아님(DB 에 저장하면 다른 값이 된다)</summary>
    MailInvalidText = 107,

    // ---- Currency (200 ~ 299) ----
    /// <summary>잔액 부족. 부분 차감을 하지 않으므로 아무것도 안 바뀐다</summary>
    NotEnoughCurrency = 200,
    /// <summary>알 수 없는 재화 종류(None 포함)</summary>
    UnknownCurrencyType = 201,
    /// <summary>증감량이 음수(증가/감소를 한 함수로 섞지 않는다)</summary>
    InvalidCurrencyAmount = 202,
    /// <summary>더하면 재화가 int64 상한을 넘는다. 아무것도 안 바뀐다</summary>
    CurrencyOverflow = 203,

    // ---- Login (300 ~ 399) ----
    // **그 이름이 없는 것은 실패가 아니다** -- 그 자리에서 만들고 성공으로 돌려준다(Src/Server/Sql/players.sql 의 usp_players_upsert 가
    // 자동 생성 경로다). 그래서 "없는 플레이어"에 해당하는 코드가 여기 없고, 있어서도 안 된다. 다만 만들려면 직업이 있어야 해서,
    // 요청에 직업이 없으면 LoginClassRequired 로 "골라서 다시 보내라"를 돌려준다(아무것도 만들지 않았다).
    /// <summary>아이디/비밀번호가 비었거나 길이 제한을 넘음</summary>
    LoginInvalidInput = 300,
    /// <summary>그 이름은 있는데 비밀번호가 다름</summary>
    LoginWrongPassword = 301,
    /// <summary>DB 조회/생성이 실패했다(재시도하면 될 수 있다)</summary>
    LoginDbFailure = 302,
    /// <summary>이미 로그인한 연결이 또 보냄</summary>
    LoginAlreadyAuthenticated = 303,
    /// <summary>인증은 됐는데 입장시킬 존이 아직 World 에 붙지 않음</summary>
    LoginNoZoneAvailable = 304,
    /// <summary>같은 연결의 앞선 로그인이 아직 DB 를 다녀오는 중</summary>
    LoginInProgress = 305,
    /// <summary>같은 계정의 앞선 접속이 아직 퇴장 중(잠시 뒤 다시 보낸다)</summary>
    LoginPreviousSessionClosing = 306,
    /// <summary>그 이름이 없어 새로 만든다 -- 직업을 골라 같은 요청을 직업과 함께 다시 보낸다</summary>
    LoginClassRequired = 307,
    /// <summary>오프라인 봇 로그인의 토큰이 없거나 틀렸거나 이미 썼거나 시간이 지났다(C2WOfflineLogin)</summary>
    LoginOfflineTokenInvalid = 308,

    // ---- Item (400 ~ 499) ----
    /// <summary>새 묶음을 만들 칸이 없다(Common::kMaxBagSlots)</summary>
    BagFull = 400,
    /// <summary>그 itemId 묶음이 가방에 없다</summary>
    ItemNotFound = 401,
    /// <summary>알 수 없는 아이템 종류(None 포함)</summary>
    UnknownItemType = 402,
    /// <summary>개수가 1보다 작거나 상한(살 때 Common::kMaxShopBuyCount, 팔 때 가진 수)을 넘는다</summary>
    InvalidItemCount = 403,
    /// <summary>먹을 수 없는 아이템이다(물약만, items.csv item_type)</summary>
    ItemNotUsable = 404,
    /// <summary>쓰러진 사람은 물약을 먹지 못한다</summary>
    ItemUserDead = 405,
    /// <summary>상점이 사지 않는 아이템이다(items.csv sell_price 0)</summary>
    ItemNotSellable = 406,
    /// <summary>먹어도 하나도 차지 않는다(HP 물약에 HP 가득, MP 물약에 MP 가득). 물약은 줄지 않는다</summary>
    ItemNoEffect = 407,

    // ---- Loot (500 ~ 599) ----
    /// <summary>그 unitId 의 룻이 이 존에 없다(이미 사라졌거나 룻이 아니다)</summary>
    LootNotFound = 500,
    /// <summary>줍는 거리(Common::kPickupRange) 밖</summary>
    LootTooFar = 501,
    /// <summary>다른 사람이 먼저 주웠다(또는 막 사라지는 중)</summary>
    LootAlreadyTaken = 502,
    /// <summary>존을 옮기는 중이라 줍지 않았다(룻은 그대로 남는다)</summary>
    ZoneTransferInProgress = 503,
    /// <summary>죽은 사람은 줍지 못한다(부활한 뒤 다시)</summary>
    LootPickerDead = 504,

    // ---- Level (600 ~ 699) ----
    /// <summary>경험치 증가량이 음수(LevelModel::AddExp -- 경험치를 깎는 길은 없다)</summary>
    InvalidExpAmount = 600,

    // ---- Offline (700 ~ 799) ----
    /// <summary>존 안에 들어와 있지 않다(로그인 전·퇴장 중·끊기 요청 뒤)</summary>
    OfflineNotInZone = 700,
    /// <summary>BotServer 가 World 에 붙어 있지 않다</summary>
    OfflineBotServerDown = 701,
    /// <summary>경로 지점이 없거나 상한보다 많거나 좌표가 유한하지 않거나 어느 존에도 없다</summary>
    OfflineInvalidPath = 702,
    /// <summary>기술 번호가 0 이거나 그 직업의 기술이 아니다(classes.csv skills 열)</summary>
    OfflineInvalidSkill = 703,
    /// <summary>이 접속이 이미 서버 봇이다(봇이 다시 오프라인을 걸 수 없다)</summary>
    OfflineAlreadyBot = 704,
    /// <summary>앞서 보낸 시작의 토큰이 아직 쓰이지 않았다(봇이 들어오거나 토큰 유효 시간이 지난 뒤 다시)</summary>
    OfflineAlreadyStarted = 705,

    // ---- Npc (800 ~ 899) ----
    /// <summary>그 번호의 상점 NPC 가 이 존에 없다(npcs.csv, role shop)</summary>
    NpcNotFound = 800,
    /// <summary>상점 NPC 와의 거리가 Common::kNpcShopRange 밖이다</summary>
    NpcTooFar = 801,
    /// <summary>그 NPC 가 팔지 않는 아이템이다(npc_shop_items.csv)</summary>
    ShopItemNotSold = 802,

    // 예약(쓰지 않는 값, 재사용 금지): 102
}
