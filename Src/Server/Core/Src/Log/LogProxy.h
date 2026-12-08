#pragma once

#include "Server/Core/Src/Log/LogEntry.h"

namespace Core
{
    // 상태가 없어 전역 LOG 하나를 어느 스레드에서든 같이 쓴다.
    class LogProxy
    {
    public:
        template <LogCategoryType TCategory>
        LogEntry<TCategory> Debug(const TCategory category, const std::string_view message) const
        {
            return LogEntry<TCategory>(ELogLevel::Debug, category, message);
        }

        template <LogCategoryType TCategory>
        LogEntry<TCategory> Info(const TCategory category, const std::string_view message) const
        {
            return LogEntry<TCategory>(ELogLevel::Info, category, message);
        }

        template <LogCategoryType TCategory>
        LogEntry<TCategory> Warning(const TCategory category, const std::string_view message) const
        {
            return LogEntry<TCategory>(ELogLevel::Warning, category, message);
        }

        template <LogCategoryType TCategory>
        LogEntry<TCategory> Error(const TCategory category, const std::string_view message) const
        {
            return LogEntry<TCategory>(ELogLevel::Error, category, message);
        }
    };

    inline LogProxy LOG;
}

using Core::LOG;
