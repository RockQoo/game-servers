#pragma once

#include "Server/Core/Src/Pipeline/Types.h"
#include "Server/Common/Gen/BotWorld.h"
#include "Server/Common/Gen/Limit.h"
#include "Server/Common/Gen/Ping.h"

// 기본값은 여기에만 적는다(테스트도 이 기본값으로 돈다).
struct LoginLimits
{
    static constexpr size_t kDefaultMaxNameBytes = 96;
    static constexpr size_t kDefaultMaxPasswordBytes = 128;
    static constexpr size_t kDefaultMaxOfflineTokenFailures = 3;
    // UTF-16 한 단위를 UTF-8 로 쓰면 최대 바이트 수
    static constexpr size_t kMaxUtf8BytesPerNameChar = 3;

    // 한글은 UTF-8 3바이트라 바이트 상한은 넉넉히 잡고 최종 판정은 글자 수(maxNameChars)로 한다.
    size_t maxNameBytes{kDefaultMaxNameBytes};

    // DB 컬럼 players.player_name NVARCHAR(32)와 짝이다: 더 크면 SP 파라미터에서 조용히 잘려 서로 다른 긴 이름이 같은 계정이 된다.
    static constexpr size_t kMaxNameCharsLimit = 32;
    size_t maxNameChars{kMaxNameCharsLimit};
    size_t maxPasswordBytes{kDefaultMaxPasswordBytes};
    // 로그인 전 한 접속이 틀린 오프라인 토큰을 이만큼 넘게 보내면 끊는다. 토큰은 BotServer 만 알아 사람 접속이 보낸 것 자체가 이상 신호다.
    size_t maxOfflineTokenFailures{kDefaultMaxOfflineTokenFailures};
};

// 로그인을 지난 이름은 BotServer 링크(오프라인 시작)에 다 들어가야 한다: UTF-16 한 단위는 UTF-8 로 3바이트까지라
// 바이트 상한(설정은 4096 까지)과 상관없이 글자 수 상한이 이름 바이트를 묶는다.
static_assert(LoginLimits::kMaxNameCharsLimit * LoginLimits::kMaxUtf8BytesPerNameChar
              <= Common::W2BOfflineStart::kMaxPlayerNameBytes);

// 존 ping 하나가 빠져도 끊기지 않게 주기 x 2 + 1초: ping 은 주기 이상 간격으로만 나가 빠지면 다음 수신이 주기 x 2 보다 조금 늦고,
// 판정이 '>='라 딱 두 배면 그 순간 끊긴다. 로비 주기는 더 짧아 같이 덮인다. 주기(ping.yml)를 늘리면 같이 오른다.
inline constexpr std::chrono::milliseconds kMinKeepAliveTimeout{2 * Common::kZonePingIntervalMs + 1000};

// 로비 ping 만 보내며 로그인하지 않는 연결은 끊지 않는다: 직업 고르기 화면에 머무는 사람과 구별하지 않는다.
// 기본값은 여기에만 적는다(테스트도 이 기본값으로 돈다).
struct KeepAliveSettings
{
    static constexpr std::chrono::milliseconds kDefaultTimeout{13000};
    static constexpr std::chrono::milliseconds kDefaultCheckInterval{1000};

    // 0 = 끔. 13초: 존 ping(5초) 한 번 빠져도 남고 두 번 빠지면(다음 수신 15초 뒤) 끊긴다.
    std::chrono::milliseconds timeout{kDefaultTimeout};

    // 끊기는 시각은 timeout ~ timeout + 이 값 사이다.
    std::chrono::milliseconds checkInterval{kDefaultCheckInterval};
};

struct WorldConfig
{
    static constexpr uint16_t kDefaultGatewayPort = 9100;
    static constexpr uint16_t kDefaultZonePort = 9200;
    static constexpr uint16_t kDefaultBotPort = 9300;
    static constexpr size_t kDefaultBasicThreadCount = 8;
    static constexpr size_t kDefaultDbThreadCount = 4;
    static constexpr std::chrono::milliseconds kDefaultStatsDumpInterval{10000};
    static constexpr int32_t kDefaultChannelCapacity = 200;
    static constexpr int32_t kDefaultDbMaxAttempts = 3;
    static constexpr std::chrono::milliseconds kDefaultOfflineTicketTtl{30000};

    uint16_t gatewayPort{kDefaultGatewayPort};
    uint16_t zonePort{kDefaultZonePort};
    uint16_t botPort{kDefaultBotPort};

    // 루프백이 기본인 이유: 세 포트 모두 인증 없는 서버끼리 링크라, 모든 인터페이스에 열면 아무 호스트나 클라이언트 봉투·존 등록을
    // 주입하거나 BotServer 자리를 먼저 차지해 오프라인 토큰을 받을 수 있다. 서버를 여러 대로 나눌 때만 내부망 주소로 바꾼다.
    std::string bindAddress{"127.0.0.1"};

    size_t ioThreadCount{2};

    // Gateway·Zone 링크 양방향에 같은 값.
    uint32_t maxBodyBytes{static_cast<uint32_t>(Common::kMaxFrameBodyBytes)};

    size_t basicThreadCount{kDefaultBasicThreadCount};

    // 개발 머신 기준 값이다.
    size_t dbThreadCount{kDefaultDbThreadCount};

    // 0 = 끔.
    std::chrono::milliseconds statsDumpInterval{kDefaultStatsDumpInterval};

    // 0 = 끔. 켜면 10초 통계는 띄우지 않는다(같은 히스토그램을 비우며 읽는다).
    std::chrono::milliseconds perfInterval{0};
    // perf_ms 가 0 이면 이 값과 상관없이 끈다. 0 이면 [Perf] 줄은 찍되 위치별 할당은 세지 않는다(계수기 비용을 빼고 잴 때).
    bool shouldCountAllocs{true};

    // 넘을 수 있는 기준이다(거절하지 않는다).
    int32_t channelCapacity{kDefaultChannelCapacity};

    // 일시 오류 때 처음 포함 시도 횟수.
    int32_t dbMaxAttempts{kDefaultDbMaxAttempts};

    LoginLimits login{};

    KeepAliveSettings keepAlive{};

    // 오프라인 봇 일회용 토큰의 유효 시간(BotRegistry).
    std::chrono::milliseconds offlineTicketTtl{kDefaultOfflineTicketTtl};

    // 데이터 표 폴더. World 는 classes.csv 의 skills 열만 읽는다(ClassSkills).
    std::string dataDir{"data"};

    // 개발 기본값이다. 실제 값은 환경 변수 GAME_SERVERS_DB_CONN 으로 덮는다(cfg 는 커밋되는 파일).
    // 드라이버 17 은 개발 머신에 깔린 것이다. 18 이면 환경 변수로 덮는다(18 은 기본이 암호화라 TrustServerCertificate 필수).
    std::string dbConnectionString{
        "Driver={ODBC Driver 17 for SQL Server};Server=127.0.0.1,1433;Database=game_db;"
        "UID=game_db;PWD=0000;TrustServerCertificate=yes;"};
};

// 기본값은 위 구조체에만 적는다: 읽는 쪽이 구조체의 현재 값을 fallback 으로 넘긴다.
// 틀린 값은 예외로 기동을 멈추고, 오타 키는 WarnUnusedKeys 가 알린다.
[[nodiscard]] WorldConfig LoadConfig(const std::string& path);
