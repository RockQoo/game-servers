#include "pch.h"
#include "Server/Core/Src/Base/ServerMain.h"

#include "Server/Core/Src/Base/CrashDump.h"

namespace Core
{
    int32_t RunServerMain(const std::filesystem::path& logFilePath, const std::function<int32_t()>& body)
    {
        Logger::Instance().Initialize(logFilePath, ELogLevel::Info);

        CrashDump::Install({.afterCrash = [] { Logger::Instance().Flush(); }});

        try
        {
            return body();
        }
        catch (const std::exception& ex)
        {
            LOG.Error(ELogCategory::General, "치명적 오류").KV("Message", ex.what());
            return EXIT_FAILURE;
        }
    }
}
