#include "pch.h"
#include "App/BotConfig.h"

#include "Server/Common/Gen/ClientWorld.h"
#include "Server/Common/Gen/Limit.h"
#include "Server/Common/Src/ServerConfig.h"
#include "Server/Core/Src/Base/EnumNames.h"

namespace
{
    // 계정 이름 = prefix + "_" + 번호. World 의 이름 길이 검사(world.cfg)보다 넉넉히 짧게 묶어 둔다.
    constexpr size_t kMaxPrefixBytes = 16;
    constexpr size_t kMaxPasswordBytes = 64;

    // 설정 키마다 받는 범위. 밖이면 기동을 멈춘다.
    constexpr int32_t kMaxOfflineBotsLimit = 10'000;
    constexpr int32_t kMinLoginTimeoutMs = 1000;
    constexpr int32_t kMaxLoginTimeoutMs = 600'000;
    constexpr int32_t kMaxRestMs = 600'000;
    constexpr int32_t kMaxRestCooldownMs = 600'000;
    constexpr double kMaxHuntRange = 200.0;
    constexpr double kMaxLootRange = 200.0;
    constexpr int32_t kMaxLegTimeoutMs = 3'600'000;
    constexpr double kMinSpeedRatio = 0.1;
    constexpr int32_t kMaxLoggingInLimit = 1000;
    constexpr int32_t kMaxConnectIntervalMs = 60'000;
    constexpr int32_t kMinReconnectMs = 100;
    constexpr int32_t kMaxReconnectMs = 600'000;

    // 설정은 백분율(brain.rest_below_percent), 구조체는 비율(restBelowRatio)
    constexpr int32_t kPercentScale = 100;
    constexpr float kPercentScaleFloat = 100.0f;

    constexpr std::array kClassModeNames{
        Core::EnumName{"alternate", EDevBotClassMode::Alternate},
        Core::EnumName{"knight", EDevBotClassMode::Knight},
        Core::EnumName{"mage", EDevBotClassMode::Mage},
        Core::EnumName{"archer", EDevBotClassMode::Archer},
    };

    [[nodiscard]] EDevBotClassMode ParseClassMode(const std::string& text)
    {
        if (const auto mode = Core::FindEnum(kClassModeNames, text))
        {
            return *mode;
        }
        throw std::runtime_error(std::format("dev_bots.class({}) 는 alternate·knight·mage·archer 중 하나여야 한다", text));
    }

    [[nodiscard]] float ParseFloat(const std::string_view text)
    {
        float value{};
        const auto* end = text.data() + text.size();
        const auto [ptr, error] = std::from_chars(text.data(), end, value);
        if (error != std::errc{} || ptr != end || !std::isfinite(value))
        {
            throw std::runtime_error(std::format("좌표({}) 가 실수가 아니다", text));
        }
        return value;
    }

    [[nodiscard]] std::string_view Trim(std::string_view text)
    {
        while (!text.empty() && text.front() == ' ')
        {
            text.remove_prefix(1);
        }
        while (!text.empty() && text.back() == ' ')
        {
            text.remove_suffix(1);
        }
        return text;
    }
}

std::vector<Common::Position> ParsePath(const std::string_view text)
{
    std::vector<Common::Position> pathPoints;
    for (const auto point : std::views::split(text, ';'))
    {
        const auto pointText = Trim(std::string_view(point.begin(), point.end()));
        if (pointText.empty())
        {
            continue;
        }
        const auto comma = pointText.find(',');
        if (comma == std::string_view::npos)
        {
            throw std::runtime_error(std::format("경로 지점({}) 은 x,y 여야 한다", pointText));
        }
        pathPoints.push_back(Common::Position{ParseFloat(Trim(pointText.substr(0, comma))),
                                        ParseFloat(Trim(pointText.substr(comma + 1)))});
    }
    if (pathPoints.size() > Common::C2WOfflineStart::kMaxWaypoints)
    {
        throw std::runtime_error(
            std::format("경로 지점이 {}개다(최대 {})", pathPoints.size(), Common::C2WOfflineStart::kMaxWaypoints));
    }
    return pathPoints;
}

std::string DevBotName(const std::string_view prefix, const size_t index)
{
    return std::format("{}_{}", prefix, index + 1);
}

Common::ECharacterClass DevBotClass(const EDevBotClassMode mode, const size_t index) noexcept
{
    switch (mode)
    {
    case EDevBotClassMode::Knight:
        return Common::ECharacterClass::Knight;
    case EDevBotClassMode::Mage:
        return Common::ECharacterClass::Mage;
    case EDevBotClassMode::Archer:
        return Common::ECharacterClass::Archer;
    case EDevBotClassMode::Alternate:
        break;
    }
    // 이미 있는 계정은 처음 만들 때의 직업 그대로다(서버가 직업 없는 로그인에 저장된 직업을 준다).
    constexpr std::array kAlternateClasses{Common::ECharacterClass::Knight, Common::ECharacterClass::Mage,
                                           Common::ECharacterClass::Archer};
    return kAlternateClasses.at(index % kAlternateClasses.size());
}

BotConfig LoadConfig(const std::string& path)
{
    const auto file = Common::LoadConfigFile(path);

    BotConfig config{};
    config.gatewayHost = file.GetString("gateway_host", config.gatewayHost);
    config.gatewayPort = file.GetPort("gateway_port", config.gatewayPort);
    config.worldHost = file.GetString("world_host", config.worldHost);
    config.worldPort = file.GetPort("world_port", config.worldPort);
    config.ioThreadCount = file.GetSize("io_threads", config.ioThreadCount);
    config.dataDir = file.GetString("data.dir", config.dataDir);
    config.maxOfflineBots = static_cast<size_t>(
        file.GetInt64("offline.max_bots", static_cast<int64_t>(config.maxOfflineBots), 1, kMaxOfflineBotsLimit));
    config.loginTimeout = std::chrono::milliseconds{
        file.GetInt64("login_timeout_ms", config.loginTimeout.count(), kMinLoginTimeoutMs, kMaxLoginTimeoutMs)};

    auto& brain = config.brain;
    brain.restBelowRatio = static_cast<float>(file.GetInt64("brain.rest_below_percent",
        static_cast<int64_t>(brain.restBelowRatio * kPercentScale), 0, kPercentScale)) / kPercentScaleFloat;
    brain.restDuration = std::chrono::milliseconds{
        file.GetInt64("brain.rest_ms", brain.restDuration.count(), 0, kMaxRestMs)};
    brain.restCooldown = std::chrono::milliseconds{
        file.GetInt64("brain.rest_cooldown_ms", brain.restCooldown.count(), 0, kMaxRestCooldownMs)};
    brain.huntRange = static_cast<float>(file.GetDouble("brain.hunt_range", brain.huntRange, 1.0, kMaxHuntRange));
    brain.lootRange = static_cast<float>(file.GetDouble("brain.loot_range", brain.lootRange, 1.0, kMaxLootRange));
    brain.legTimeout = std::chrono::milliseconds{
        file.GetInt64("brain.leg_timeout_ms", brain.legTimeout.count(), 0, kMaxLegTimeoutMs)};
    brain.speedRatio = static_cast<float>(file.GetDouble("brain.speed_ratio", brain.speedRatio, kMinSpeedRatio, 1.0));

    auto& dev = config.devBots;
    dev.count = static_cast<size_t>(
        file.GetInt64("dev_bots.count", static_cast<int64_t>(dev.count), 0, DevBotConfig::kCountLimit));
    dev.prefix = file.GetString("dev_bots.prefix", dev.prefix);
    dev.password = file.GetString("dev_bots.password", dev.password);
    dev.classMode = ParseClassMode(file.GetString("dev_bots.class", "alternate"));
    dev.pathPoints = ParsePath(file.GetString("dev_bots.path", ""));
    dev.randomPoints = static_cast<size_t>(file.GetInt64("dev_bots.random_points",
                                                         static_cast<int64_t>(dev.randomPoints), 1,
                                                         static_cast<int64_t>(Common::C2WOfflineStart::kMaxWaypoints)));
    dev.maxLoggingIn = static_cast<size_t>(
        file.GetInt64("dev_bots.max_logging_in", static_cast<int64_t>(dev.maxLoggingIn), 1, kMaxLoggingInLimit));
    dev.connectInterval = std::chrono::milliseconds{
        file.GetInt64("dev_bots.connect_interval_ms", dev.connectInterval.count(), 0, kMaxConnectIntervalMs)};
    dev.reconnectDelay = std::chrono::milliseconds{
        file.GetInt64("dev_bots.reconnect_ms", dev.reconnectDelay.count(), kMinReconnectMs, kMaxReconnectMs)};

    // 이름 규칙이 어긋나면 World 가 로그인마다 LoginInvalidInput 으로 답해 봇이 영영 못 들어온다 -- 기동 때 멈춘다.
    if (dev.prefix.empty() || dev.prefix.size() > kMaxPrefixBytes
        || !std::ranges::all_of(dev.prefix, [](const char c)
                                {
                                    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
                                        || c == '_';
                                }))
    {
        throw std::runtime_error(std::format("dev_bots.prefix({}) 는 영문·숫자·_ 1~{}자여야 한다", dev.prefix, kMaxPrefixBytes));
    }
    if (dev.password.empty() || dev.password.size() > kMaxPasswordBytes)
    {
        throw std::runtime_error(std::format("dev_bots.password 는 1~{}바이트여야 한다", kMaxPasswordBytes));
    }

    file.WarnUnusedKeys();
    return config;
}

Core::PacketLimits ClientLinkLimits() noexcept
{
    return {.maxReceiveBody = static_cast<uint32_t>(Common::kMaxFrameBodyBytes),
            .maxSendBody = static_cast<uint32_t>(Common::kMaxClientSendBodyBytes)};
}

Core::PacketLimits WorldLinkLimits() noexcept
{
    return {.maxReceiveBody = static_cast<uint32_t>(Common::kMaxFrameBodyBytes),
            .maxSendBody = static_cast<uint32_t>(Common::kMaxFrameBodyBytes)};
}
