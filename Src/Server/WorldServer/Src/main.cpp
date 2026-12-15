#include "pch.h"
#include "App/WorldApp.h"
#include "Server/Core/Src/Base/ServerMain.h"

#include "App/WorldConfig.h"
#include "Cli/DbCheck.h"
#include "Cli/IdTest.h"

#include "Server/Common/Src/NodeId.h"
#include "Server/Core/Src/Base/RUID.h"

namespace
{
    // --idtest <노드번호> <스레드수> <스레드당개수> 까지 있어야 하는 인자 수(실행 파일 이름 포함)
    constexpr int32_t kIdTestArgCount = 5;
}

int main(const int argc, char* argv[])
{
    // Debug 는 끈다(RunServerMain 은 Info): UnitOfWork 태스크 로그처럼 요청량에 비례해 늘어나는 항목이 있다.
    return Core::RunServerMain("logs/world_server.log", [&]
    {
        const bool hasConfigArg = argc > 1 && std::string_view(argv[1]).substr(0, 2) != "--";
        auto config = LoadConfig(hasConfigArg ? argv[1] : "config/world.cfg");

        if (argc > 1 && std::string_view(argv[1]) == "--dbcheck")
        {
            return RunDbCheck(config.dbConnectionString);
        }

        if (argc > 1 && std::string_view(argv[1]) == "--idtest")
        {
            if (argc < kIdTestArgCount)
            {
                std::cout << "사용법: WorldServer.exe --idtest <노드번호> <스레드수> <스레드당개수> [random]\n";
                return EXIT_FAILURE;
            }

            const auto nodeId = static_cast<uint32_t>(std::strtoul(argv[2], nullptr, 10));
            const auto threadCount = static_cast<size_t>(std::strtoull(argv[3], nullptr, 10));
            const auto perThread = static_cast<size_t>(std::strtoull(argv[4], nullptr, 10));
            const bool isRandomMode = (argc > 5 && std::string_view(argv[5]) == "random");

            if (threadCount == 0 || perThread == 0)
            {
                std::cout << "[idtest] 스레드 수와 개수는 1 이상이어야 합니다.\n";
                return EXIT_FAILURE;
            }

            return RunIdTest(config.dbConnectionString, nodeId, threadCount, perThread, isRandomMode);
        }

        // --idtest 분기보다 뒤에 있어야 한다: 그 모드가 인자 노드 번호로 먼저 Init 하므로 두 번째 Init 이 되면 중단된다.
        // World 를 여러 대로 늘리면 World 대역(NodeId.h) 안에서 다음 번호를 준다.
        Core::Ruid::Init(Common::kNodeIdWorldBegin);

        WorldApp app(std::move(config));
        app.Run();
        return EXIT_SUCCESS;
    });
}
