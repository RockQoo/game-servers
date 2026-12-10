#include "pch.h"
#include "App/GatewayApp.h"
#include "Server/Core/Src/Base/ServerMain.h"

#include "App/GatewayConfig.h"

int main(const int argc, char** argv)
{
    return Core::RunServerMain("logs/gateway_server.log", [&]
    {
        auto config = LoadConfig(argc > 1 ? argv[1] : "config/gateway.cfg");

        GatewayApp app(std::move(config));
        app.Run();
        return EXIT_SUCCESS;
    });
}
