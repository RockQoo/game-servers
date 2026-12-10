#pragma once

#include "Server/Core/Src/Log/LogEntry.h"

namespace Core
{
    // 상태가 없어 전역 LOG 하나를 어느 스레드에서든 같이 쓴다.
    // [[nodiscard]] 를 붙이지 않는다: 돌려준 LogEntry 는 문장 끝 소멸자에서 쓰이므로 버리는 것이 정상 사용이다(LOG.Info(...).KV(...);).
    // NOLINTBEGIN(modernize-use-nodiscard)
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
    // NOLINTEND(modernize-use-nodiscard)

    inline LogProxy LOG;
}

using Core::LOG;
