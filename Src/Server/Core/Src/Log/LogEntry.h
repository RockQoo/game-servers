#pragma once

#include "Server/Core/Src/Log/LogLevel.h"
#include "Server/Core/Src/Log/Logger.h"

namespace Core
{
    // ToString(TCategory) 는 ADL 로 찾으므로 카테고리 enum 과 같은 namespace 에 둔다.
    template <typename TCategory>
    concept LogCategoryType = std::is_enum_v<TCategory> &&
        requires(const TCategory category) { { ToString(category) } -> std::convertible_to<std::string_view>; };

    // 문장이 끝나 임시 객체가 소멸할 때 한 줄을 쓴다. LOG.Info(...) 만 써도 되므로 LogProxy 에 [[nodiscard]] 를 붙이지 않는다.
    // 함정: KV 는 반드시 `*this` 참조를 돌려준다 -- 값이면 호출마다 소멸자가 돌아 불완전한 줄이 여러 번 찍힌다.
    template <LogCategoryType TCategory>
    class LogEntry
    {
    public:
        // 꺼진 레벨이면 포맷·할당을 전부 건너뛴다. message 는 곧바로 _line 에 구우므로 string_view 다(값이면 매번 힙 할당).
        LogEntry(const ELogLevel level, const TCategory category, const std::string_view message)
            : _level(level)
            , _enabled(Logger::Instance().IsEnabled(level))
        {
            if (_enabled)
            {
                _line = std::format("[{}] {}", ToString(category), message);
            }
        }

        // 소멸자는 암묵적 noexcept 라 Write 가 던지면 terminate 다: 예외를 삼키고 그 줄만 버린다.
        // 재현: ZoneTests LogEntryAllocFailureTest
        ~LogEntry()
        {
            if (_enabled)
            {
                try
                {
                    Logger::Instance().Write(_level, _line);
                }
                catch (...)
                {
                }
            }
        }

        LogEntry(const LogEntry&) = delete;
        LogEntry& operator=(const LogEntry&) = delete;
        LogEntry(LogEntry&&) = delete;
        LogEntry& operator=(LogEntry&&) = delete;

        template <typename T>
        LogEntry& KV(const std::string_view key, const T& value)
        {
            if (_enabled)
            {
                AppendField(std::format("{} : {}", key, value));
            }
            return *this;
        }

    private:
        void AppendField(const std::string_view field)
        {
            _line += _hasFields ? ", " : " . ";
            _line += field;
            _hasFields = true;
        }

        ELogLevel _level;
        bool _enabled;
        std::string _line;
        bool _hasFields{false};
    };
}
