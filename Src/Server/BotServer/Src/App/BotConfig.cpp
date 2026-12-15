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

    constexpr std::array kClassModeNames{
        Core::EnumName{"alternate", EDevBotClassMode::Alternate},
        Core::EnumName{"knight", EDevBotClassMode::Knight},
        Core::EnumName{"mage", EDevBotClassMode::Mage},
    };

    [[nodiscard]] EDevBotClassMode ParseClassMode(const std::string& text)
    {
        if (const auto mode = Core::FindEnum(kClassModeNames, text))
        {
            return *mode;
        }
        throw std::runtime_error(std::format("dev_bots.class({}) 는 alternate·knight·mage 중 하나여야 한다", text));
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
    case EDevBotClassMode::Alternate:
        break;
    }
    return index % 2 == 0 ? Common::ECharacterClass::Knight : Common::ECharacterClass::Mage;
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
        file.GetInt64("offline.max_bots", static_cast<int64_t>(config.maxOfflineBots), 1, 10'000));
    config.loginTimeout = std::chrono::milliseconds{
        file.GetInt64("login_timeout_ms", config.loginTimeout.count(), 1000, 600'000)};

    auto& brain = config.brain;
    brain.restBelowRatio = static_cast<float>(file.GetInt64("brain.rest_below_percent",
                                                            static_cast<int64_t>(brain.restBelowRatio * 100), 0, 100))
        / 100.0f;
    brain.restDuration = std::chrono::milliseconds{
        file.GetInt64("brain.rest_ms", brain.restDuration.count(), 0, 600'000)};
    brain.restCooldown = std::chrono::milliseconds{
        file.GetInt64("brain.rest_cooldown_ms", brain.restCooldown.count(), 0, 600'000)};
    brain.huntRange = static_cast<float>(file.GetDouble("brain.hunt_range", brain.huntRange, 1.0, 200.0));
    brain.lootRange = static_cast<float>(file.GetDouble("brain.loot_range", brain.lootRange, 1.0, 200.0));
    brain.legTimeout = std::chrono::milliseconds{
        file.GetInt64("brain.leg_timeout_ms", brain.legTimeout.count(), 0, 3'600'000)};
    brain.speedRatio = static_cast<float>(file.GetDouble("brain.speed_ratio", brain.speedRatio, 0.1, 1.0));

    auto& dev = config.devBots;
    dev.count = static_cast<size_t>(file.GetInt64("dev_bots.count", static_cast<int64_t>(dev.count), 0, 10'000));
    dev.prefix = file.GetString("dev_bots.prefix", dev.prefix);
    dev.password = file.GetString("dev_bots.password", dev.password);
    dev.classMode = ParseClassMode(file.GetString("dev_bots.class", "alternate"));
    dev.pathPoints = ParsePath(file.GetString("dev_bots.path", ""));
    dev.randomPoints = static_cast<size_t>(file.GetInt64("dev_bots.random_points",
                                                         static_cast<int64_t>(dev.randomPoints), 1,
                                                         static_cast<int64_t>(Common::C2WOfflineStart::kMaxWaypoints)));
    dev.maxLoggingIn = static_cast<size_t>(
        file.GetInt64("dev_bots.max_logging_in", static_cast<int64_t>(dev.maxLoggingIn), 1, 1000));
    dev.connectInterval = std::chrono::milliseconds{
        file.GetInt64("dev_bots.connect_interval_ms", dev.connectInterval.count(), 0, 60'000)};
    dev.reconnectDelay = std::chrono::milliseconds{
        file.GetInt64("dev_bots.reconnect_ms", dev.reconnectDelay.count(), 100, 600'000)};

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
