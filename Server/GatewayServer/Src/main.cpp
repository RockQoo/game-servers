#include "pch.h"
#include "App/GatewayApp.h"
#include "Server/Core/Src/Base/CrashDump.h"

#include "App/GatewayConfig.h"

int main(const int argc, char** argv)
{
    Core::Logger::Instance().Initialize("logs/gateway_server.log", Core::ELogLevel::Info);

    // 크래시(접근 위반, terminate, abort)가 나면 dumps/ 에 덤프를 남기고 남은 로그를 비운 뒤 끝낸다.
    Core::CrashDump::Install({.afterCrash = [] { Core::Logger::Instance().Flush(); }});

    try
    {
        // 설정 파일 경로는 인자로 덮을 수 있다 -- 같은 실행 파일로 다른 설정을 띄울 때 쓴다.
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
