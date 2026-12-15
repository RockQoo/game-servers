#include "pch.h"
#include "App/BotApp.h"
#include "Server/Core/Src/Base/ServerMain.h"

#include "App/BotConfig.h"
#include "Data/BotGameData.h"

int main(const int argc, char** argv)
{
    return Core::RunServerMain("logs/bot_server.log", [&]
    {
        // 인자: [설정 파일] [--dev-bots=N]. --dev-bots 는 bot.cfg dev_bots.count 를 덮는다(start-servers.ps1 -DevBots, 데모).
        std::string configPath = "config/bot.cfg";
        std::optional<size_t> devBots;
        for (int32_t i = 1; i < argc; ++i)
        {
            const std::string_view arg = argv[i];
            if (constexpr std::string_view kDevBots = "--dev-bots="; arg.starts_with(kDevBots))
            {
                size_t count{};
                const auto text = arg.substr(kDevBots.size());
                if (const auto [ptr, error] = std::from_chars(text.data(), text.data() + text.size(), count);
                    error != std::errc{} || ptr != text.data() + text.size() || count > DevBotConfig::kCountLimit)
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
        return EXIT_SUCCESS;
    });
}
