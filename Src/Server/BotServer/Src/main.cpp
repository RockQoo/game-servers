#include "pch.h"
#include "App/BotApp.h"
#include "Server/Core/Src/Base/CrashDump.h"

#include "App/BotConfig.h"
#include "Data/BotGameData.h"

int main(const int argc, char** argv)
{
    Core::Logger::Instance().Initialize("logs/bot_server.log", Core::ELogLevel::Info);

    Core::CrashDump::Install({.afterCrash = [] { Core::Logger::Instance().Flush(); }});

    try
    {
        // 인자: [설정 파일] [--dev-bots=N]. --dev-bots 는 bot.cfg dev_bots.count 를 덮는다(start-servers.ps1 -DevBots, 데모).
        std::string configPath = "config/bot.cfg";
        std::optional<size_t> devBots;
        for (int i = 1; i < argc; ++i)
        {
            const std::string_view arg = argv[i];
            if (constexpr std::string_view kDevBots = "--dev-bots="; arg.starts_with(kDevBots))
            {
                size_t count{};
                const auto text = arg.substr(kDevBots.size());
                if (const auto [ptr, error] = std::from_chars(text.data(), text.data() + text.size(), count);
                    error != std::errc{} || ptr != text.data() + text.size() || count > 10'000)
                {
                    throw std::runtime_error(std::format("--dev-bots({}) 는 0~10000 이어야 한다", text));
                }
                devBots = count;
            }
            else
            {
                configPath = arg;
            }
        }

        auto config = LoadConfig(configPath);
        if (devBots)
        {
            config.devBots.count = *devBots;
        }
        auto data = BotGameData::Load(config.dataDir);

        BotApp app(std::move(config), std::move(data));
        app.Run();
    }
    catch (const std::exception& ex)
    {
        LOG.Error(ELogCategory::General, "치명적 오류").KV("Message", ex.what());
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}
