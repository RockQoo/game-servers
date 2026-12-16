#pragma once

#include <exception>

#include "Server/Core/Src/Log/LogEntry.h"

namespace Core
{
    // 상태가 없어 전역 LOG 하나를 어느 스레드에서든 같이 쓴다.
    // [[nodiscard]] 를 붙이지 않는다: 돌려준 LogEntry 는 문장 끝 소멸자에서 쓰이므로 버리는 것이 정상 사용이다(LOG.Info(...).KV(...);).
    // NOLINTBEGIN(modernize-use-nodiscard): 돌려준 LogEntry 를 버리는 것이 정상 사용이다(위 주석)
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

    inline LogProxy LOG; // NOLINT(RKCPP014, readability-identifier-naming): 모든 서버가 쓰는 로그 진입점이라 대문자로 눈에 띄게 둔다

    // catch (...) 안에서만 부른다(잡힌 예외를 다시 던져 가른다). std::exception 이면 message + 공통 필드 + whatKey(what()),
    // 아니면 unknownMessage + 공통 필드로 Error 한 줄. 문구가 둘인 이유: 기존 로그 grep 문구를 그대로 두려고.
    template <LogCategoryType TCategory, typename TAddFields>
    void LogCaughtException(const TCategory category, const std::string_view message,
                            const std::string_view unknownMessage, TAddFields&& addFields,
                            const std::string_view whatKey = "What")
    {
        try
        {
            throw;
        }
        catch (const std::exception& ex)
        {
            auto entry = LOG.Error(category, message);
            addFields(entry);
            entry.KV(whatKey, ex.what());
        }
        catch (...)
        {
            auto entry = LOG.Error(category, unknownMessage);
            addFields(entry);
        }
    }
}

using Core::LOG;
