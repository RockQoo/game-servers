#pragma once

#include "Server/Common/Gen/Character.h"
#include "Server/Common/Gen/ClientZone.h"
#include "Server/Core/Src/Packet/PacketHeader.h"

// 봇 하나의 판단 값(BotBrain). 오프라인 봇과 개발 봇이 같이 쓴다.
struct BotBrainConfig
{
    static constexpr float kDefaultRestBelowRatio = 0.3f;
    static constexpr std::chrono::milliseconds kDefaultRestDuration{8000};
    static constexpr std::chrono::milliseconds kDefaultRestCooldown{20000};
    static constexpr float kDefaultHuntRange = 25.0f;
    static constexpr float kDefaultLootRange = 20.0f;
    static constexpr std::chrono::milliseconds kDefaultLegTimeout{60000};
    static constexpr float kDefaultSpeedRatio = 0.8f;

    // HP 가 이 비율 밑이면 쉰다. 쉬는 동안 서버 자연 회복(zone.cfg regen.interval_ms, classes.csv hp_regen)으로 HP 가 조금 찬다.
    float restBelowRatio{kDefaultRestBelowRatio};
    std::chrono::milliseconds restDuration{kDefaultRestDuration};
    // 쉬기를 마친 뒤 이만큼은 다시 쉬지 않는다(한 번 쉬어 다 차지 않으면 바로 다시 쉬게 되는 것을 막는다).
    std::chrono::milliseconds restCooldown{kDefaultRestCooldown};
    float huntRange{kDefaultHuntRange};
    float lootRange{kDefaultLootRange};
    // 다음 경로 지점에 이만큼 닿지 못하면 닿을 때까지 사냥하지 않는다(0 = 끔). 사냥터를 지나는 경로에서 사냥만 하다 경로를 못 가지 않게.
    std::chrono::milliseconds legTimeout{kDefaultLegTimeout};
    // 직업 이동 속도에 곱한다. 1 이면 서버 이동 검사(속도 x1.2 예산)에 틱 흔들림만큼 걸릴 수 있어 낮춘다.
    float speedRatio{kDefaultSpeedRatio};
};

enum class EDevBotClassMode : uint8_t
{
    // 기사, 마법사, 궁수 차례로
    Alternate,
    Knight,
    Mage,
    Archer,
};

struct DevBotConfig
{
    static constexpr size_t kDefaultRandomPoints = 4;
    static constexpr size_t kDefaultMaxLoggingIn = 4;
    static constexpr std::chrono::milliseconds kDefaultConnectInterval{200};
    static constexpr std::chrono::milliseconds kDefaultReconnectDelay{5000};
    // dev_bots.count 와 실행 인자 --dev-bots 가 받는 상한
    static constexpr int32_t kCountLimit = 10'000;

    // 0 = 끔
    size_t count{0};
    std::string prefix{"bot"};
    std::string password{"test1234"};
    EDevBotClassMode classMode{EDevBotClassMode::Alternate};
    // 비면 들어간 존 안의 무작위 지점 randomPoints 개.
    std::vector<Common::Position> pathPoints;
    size_t randomPoints{kDefaultRandomPoints};
    // 로그인 중(접속 ~ 존 입장)인 개발 봇 수 상한. 한꺼번에 붙으면 World 의 로그인(DB)이 몰린다.
    size_t maxLoggingIn{kDefaultMaxLoggingIn};
    std::chrono::milliseconds connectInterval{kDefaultConnectInterval};
    std::chrono::milliseconds reconnectDelay{kDefaultReconnectDelay};
};

struct BotConfig
{
    static constexpr uint16_t kDefaultGatewayPort = 9000;
    static constexpr uint16_t kDefaultWorldPort = 9300;
    static constexpr size_t kDefaultMaxOfflineBots = 200;
    static constexpr std::chrono::milliseconds kDefaultLoginTimeout{15000};

    std::string gatewayHost{"127.0.0.1"};
    uint16_t gatewayPort{kDefaultGatewayPort};
    std::string worldHost{"127.0.0.1"};
    uint16_t worldPort{kDefaultWorldPort};
    size_t ioThreadCount{2};
    std::string dataDir{"data"};

    // World 가 넘긴 오프라인 시작을 이 수까지만 받는다. 넘으면 Warning 을 남기고 버린다(World 는 BotServer 가 꽉 찬 것을 모른다).
    size_t maxOfflineBots{kDefaultMaxOfflineBots};
    // 이 시간 안에 존에 못 들어가면 그만둔다(오프라인 봇) / 끊고 다시 붙는다(개발 봇).
    std::chrono::milliseconds loginTimeout{kDefaultLoginTimeout};

    BotBrainConfig brain;
    DevBotConfig devBots;
};

// 기본값은 위 구조체에만 적는다. 틀린 값은 예외로 기동을 멈추고, 오타 키는 WarnUnusedKeys 가 알린다.
[[nodiscard]] BotConfig LoadConfig(const std::string& path);

// "x,y;x,y" -> 지점 목록. 틀리면 던진다.
[[nodiscard]] std::vector<Common::Position> ParsePath(std::string_view text);

// 개발 봇 계정 이름(prefix_1 ~ prefix_N). index 는 0부터.
[[nodiscard]] std::string DevBotName(std::string_view prefix, size_t index);
[[nodiscard]] Common::ECharacterClass DevBotClass(EDevBotClassMode mode, size_t index) noexcept;

// Gateway 클라이언트 포트와 같은 상한(봇은 클라이언트다). World 링크는 서버끼리라 프레임 상한.
[[nodiscard]] Core::PacketLimits ClientLinkLimits() noexcept;
[[nodiscard]] Core::PacketLimits WorldLinkLimits() noexcept;
