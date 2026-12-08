#include "pch.h"
#include "App/WorldApp.h"
#include "Server/Core/Src/Base/CrashDump.h"

#include "App/WorldConfig.h"
#include "Cli/DbCheck.h"
#include "Cli/IdTest.h"

#include "Server/Common/Src/NodeId.h"
#include "Server/Core/Src/Base/RUID.h"

int main(const int argc, char* argv[])
{
    // Debug 는 끈다: UnitOfWork 태스크 로그처럼 요청량에 비례해 늘어나는 항목이 있다.
    Core::Logger::Instance().Initialize("logs/world_server.log", Core::ELogLevel::Info);

    Core::CrashDump::Install({.afterCrash = [] { Core::Logger::Instance().Flush(); }});

    try
    {
        const bool hasConfigArg = argc > 1 && std::string_view(argv[1]).substr(0, 2) != "--";
        auto config = LoadConfig(hasConfigArg ? argv[1] : "config/world.cfg");

        if (argc > 1 && std::string_view(argv[1]) == "--dbcheck")
        {
            return RunDbCheck(config.dbConnectionString);
        }

        if (argc > 1 && std::string_view(argv[1]) == "--idtest")
        {
            if (argc < 5)
            {
                std::cout << "사용법: WorldServer.exe --idtest <노드번호> <스레드수> <스레드당개수> [random]\n";
                return EXIT_FAILURE;
            }

            const auto nodeId = static_cast<uint32_t>(std::strtoul(argv[2], nullptr, 10));
            const auto threadCount = static_cast<size_t>(std::strtoull(argv[3], nullptr, 10));
            const auto perThread = static_cast<size_t>(std::strtoull(argv[4], nullptr, 10));
            const bool randomMode = (argc > 5 && std::string_view(argv[5]) == "random");

            if (threadCount == 0 || perThread == 0)
            {
                std::cout << "[idtest] 스레드 수와 개수는 1 이상이어야 합니다.\n";
                return EXIT_FAILURE;
            }

            return RunIdTest(config.dbConnectionString, nodeId, threadCount, perThread, randomMode);
        }

        // --idtest 분기보다 뒤에 있어야 한다: 그 모드가 인자 노드 번호로 먼저 Init 하므로 두 번째 Init 이 되면 중단된다.
        // World 를 여러 대로 늘리면 World 대역(NodeId.h) 안에서 다음 번호를 준다.
        Core::Ruid::Init(Common::kNodeIdWorldBegin);

        WorldApp app(std::move(config));
        app.Run();
    }
    catch (const std::exception& ex)
    {
        LOG.Error(ELogCategory::General, "치명적 오류").KV("Message", ex.what());
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}
