#include "pch.h"
#include "App/GatewayApp.h"
#include "Server/Core/Src/Base/CrashDump.h"

#include "App/GatewayConfig.h"

int main(const int argc, char** argv)
{
    Core::Logger::Instance().Initialize("logs/gateway_server.log", Core::ELogLevel::Info);

    Core::CrashDump::Install({.afterCrash = [] { Core::Logger::Instance().Flush(); }});

    try
    {
        auto config = LoadConfig(argc > 1 ? argv[1] : "config/gateway.cfg");

        GatewayApp app(std::move(config));
        app.Run();
    }
    catch (const std::exception& ex)
    {
        LOG.Error(ELogCategory::General, "치명적 오류").KV("Message", ex.what());
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}
