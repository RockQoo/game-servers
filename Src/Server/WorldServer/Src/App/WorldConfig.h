#pragma once

#include "Server/Core/Src/Pipeline/Types.h"
#include "Server/Common/Gen/Limit.h"
#include "Server/Common/Gen/Ping.h"

// 로그인 입력 상한(world.cfg login.max_name_bytes·login.max_name_chars·login.max_password_bytes). 설정(WorldConfig::login)이 채워
// LoginProcessor 생성자에 넘긴다. **기본값은 여기에만 적는다**(테스트도 이 기본값으로 돈다).
struct LoginLimits
{
    // players.player_name이 NVARCHAR(32)다. 바이트가 아니라 글자 수 제한이라 한글이면
    // UTF-8 3바이트씩 늘어나므로, 바이트 상한은 넉넉히 잡고 최종 판정은 글자 수(maxNameChars)로 한다.
    size_t maxNameBytes{96};

    // **DB 컬럼(players.player_name NVARCHAR(32))과 짝이다.** NVARCHAR 는 UTF-16 글자 수라
    // 바이트 상한만 보면 ASCII 33~96자가 통과하고, SP 파라미터에 대입될 때 조용히 잘려 서로 다른
    // 긴 이름이 같은 계정이 된다. 컬럼보다 크게 잡지 않는다.
    size_t maxNameChars{32};
    size_t maxPasswordBytes{128};
};

// 무패킷 시간 초과(keepalive.timeout_ms)의 최소(0 = 끔은 따로 받는다). 클라이언트가 존 안에서 보내는 ping(ping.yml ZonePingIntervalMs)을
// 하나 놓쳐도 끊기지 않게 그 주기의 두 배에 1초 여유를 더한다(2차 리뷰 C1-03). ping 은 주기 이상 간격으로만 나가므로(PingTimer.Due)
// 하나가 빠지면 다음 수신은 주기 x 2 에 프레임·봇 틱만큼 더 늦고, 판정은 '>='(KeepAlivePolicy::IsExpired)라 두 배 딱 맞춤이면 그 순간 끊긴다.
// 여유 1초는 Gateway 하한(kMinLoginTimeout = 로비 주기 + 1초)과 같다. 로비 주기는 더 짧아 같이 덮인다. 주기를 늘리면 같이 오른다.
inline constexpr std::chrono::milliseconds kMinKeepAliveTimeout{2 * Common::kZonePingIntervalMs + 1000};

// 조용히 죽은 클라이언트 연결 정리(world.cfg keepalive.*). **시간 초과는 World 가 판단한다** -- World 에 등록된 연결(로그인 전·로비·존 안)의
// 클라이언트 패킷이 timeout 동안 하나도 없으면 Gateway 에 W2GDisconnectClient 를 보내고, Gateway 는 소켓만 닫는다(정리는 평소 끊김 길).
// 로그인 전은 접속 시각부터 세고 로그인 DB 왕복 중에는 끊지 않는다(그 결말부터 다시 센다). Gateway 의 접속 직후 첫 패킷 시간 초과
// (gateway.cfg client.login_timeout_ms)는 첫 패킷 하나까지만 보므로, 첫 패킷 뒤 로그인하지 않고 조용한 연결은 여기서 끊긴다.
// 패킷을 계속 보내며 로그인하지 않는 연결(로비 ping 만)은 끊지 않는다 -- 직업 고르기 화면에 사람이 머무는 것과 구별하지 않는다.
// **기본값은 여기에만 적는다**(테스트도 이 기본값으로 돈다).
struct KeepAliveSettings
{
    // 패킷 없이 버틸 수 있는 시간. 0 이면 끈다, 그 밖은 kMinKeepAliveTimeout(11초) 이상(WorldConfig.cpp 가 기동 때 본다).
    // 클라이언트는 존 안에서 5초마다 C2WPing 을 보내므로 마지막 수신 뒤 5초·10초 ping 중 **한 번** 빠져도 끊기지 않는 값이다
    // (두 번 빠지면 다음 수신이 15초 뒤라 13초에 끊긴다). 로비(3초 주기)는 세 번까지 빠져도 남는다.
    std::chrono::milliseconds timeout{13000};

    // 검사 주기(TIMER 레인). 끊기는 시각은 timeout ~ timeout + 이 값 사이다. timeout 보다 길 수 없다.
    std::chrono::milliseconds checkInterval{1000};
};

struct WorldConfig
{
    uint16_t gatewayPort{9100};
    uint16_t zonePort{9200};

    // 위 두 포트를 열 주소. 둘 다 **서버끼리만 쓰는 내부 포트**이고 링크에 인증이 없다.
    // 그래서 기본값을 루프백으로 둔다 --
    // 모든 인터페이스에 열면 닿을 수 있는 아무 호스트가 클라이언트 봉투나 존 등록을 주입할 수
    // 있다. 서버를 여러 대로 나눌 때만 내부망 주소로 바꾼다.
    std::string bindAddress{"127.0.0.1"};

    size_t ioThreadCount{2};

    // 프레임 본문 상한(바이트, packet.max_body_bytes). Gateway·Zone 링크 양방향에 같은 값을 쓴다. 최소 Common::kMaxFrameBodyBytes(WorldConfig.cpp 주석).
    uint32_t maxBodyBytes{static_cast<uint32_t>(Common::kMaxFrameBodyBytes)};

    // BASIC 레인의 스레드 수. 링크 수신과 Main/Login 프로세서가 이 스레드들을 **공유**하고,
    // 어느 스레드로 갈지는 메시지의 ownerId가 정한다(WorldApp::InitProducers 참고).
    size_t basicThreadCount{8};

    // DB 큐 그룹의 스레드 수. **커넥션 풀 크기와 1:1이 원칙이다** -- 스레드가 커넥션보다
    // 많으면 커넥션을 기다리며 노는 스레드가 생기고, 적으면 커넥션이 논다. 개발 머신 기준의
    // 값이고, **커넥션 대기 시간**을 재서 조정한다(0이 아니면 커넥션 부족).
    size_t dbThreadCount{4};

    // 레인 통계를 로그로 남기는 주기. 0 이면 끈다.
    std::chrono::milliseconds statsDumpInterval{10000};

    // 부하 측정 지표 주기(intervals.perf_ms, README "부하 측정"). 0 = 끔(기본), 켜면 100~60000(Core::kMinPerfInterval~kMaxPerfInterval). 켜면 [Perf] 줄을 이 주기로 남기고(10초 통계는 띄우지 않는다 --
    // 같은 히스토그램을 비우며 읽는다) 할당 계수기도 켠다.
    std::chrono::milliseconds perfInterval{0};
    // 할당 계수기(perf.count_allocs, 1 기본). perf_ms 가 0 이면 이 값과 상관없이 끈다. 0 이면 [Perf] 줄은 찍되 위치별 할당은 세지 않는다
    // (계수기 자체의 비용을 빼고 재고 싶을 때).
    bool countAllocs{true};

    // 채널 하나의 정원(넘을 수 있는 기준). 차면 같은 존의 가장 한산한 채널로 보낸다(ZoneRegistry::PickChannel).
    int32_t channelCapacity{200};

    // DB 일시 오류(연결 끊김·교착 희생·타임아웃)일 때 한 트랜잭션을 몇 번까지 해 볼지(처음 포함, db.max_attempts, 1~10). DbProcessor.
    int32_t dbMaxAttempts{3};

    // 로그인 입력 상한(login.*). 기본값은 LoginLimits 에 있다.
    LoginLimits login{};

    // 클라이언트 무패킷 시간 초과(keepalive.*). 기본값은 KeepAliveSettings 에 있다.
    KeepAliveSettings keepAlive{};

    // 게임 DB(game_db) ODBC 연결 문자열. Src/Server/Config/*.cfg 는 커밋되는 파일이라 개발 기본값만 소스에
    // 두고 환경 변수 GAME_SERVERS_DB_CONN이 있으면 그걸 우선한다.
    //
    // **드라이버 버전을 박아둔 이유**: ODBC는 설치된 드라이버 이름을 문자열로 지정해야 하고,
    // 개발 머신에 깔린 것이 "ODBC Driver 17 for SQL Server"다. 18을 쓰는 환경이라면 이 값을
    // 환경 변수로 덮으면 된다(18은 기본이 암호화 연결이라 TrustServerCertificate가 필수다).
    std::string dbConnectionString{
        "Driver={ODBC Driver 17 for SQL Server};Server=127.0.0.1,1433;Database=game_db;"
        "UID=game_db;PWD=0000;TrustServerCertificate=yes;"};
};

// 설정 파일과 환경 변수를 읽어 WorldConfig 하나를 만든다.
//
// **기본값은 위 구조체에만 적는다** -- 읽는 쪽이 구조체의 현재 값을 그대로
// fallback 으로 넘기므로, 기본값이 두 군데에 적혀 갈리는 일이 없다.
// 없는 키는 기본값, 틀린 값(정수가 아니거나 범위 밖)은 예외로 기동을 멈춘다(ConfigFile::GetInt64).
// 오타 키는 WarnUnusedKeys 가 알린다.
[[nodiscard]] WorldConfig LoadConfig(const std::string& path);
