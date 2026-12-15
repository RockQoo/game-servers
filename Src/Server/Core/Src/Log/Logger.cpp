#include "pch.h"
#include "Server/Core/Src/Log/Logger.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#endif

namespace
{
    // std::tm::tm_year 는 1900년부터 센다
    constexpr int32_t kTmYearBase = 1900;

    std::string CurrentTimestamp()
    {
        const auto now = std::chrono::system_clock::now();
        const auto nowTimeT = std::chrono::system_clock::to_time_t(now);
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()) % 1000;

        std::tm tm{};
        localtime_s(&tm, &nowTimeT);

        return std::format("{:04}-{:02}-{:02} {:02}:{:02}:{:02}.{:03}",
                            tm.tm_year + kTmYearBase, tm.tm_mon + 1, tm.tm_mday,
                            tm.tm_hour, tm.tm_min, tm.tm_sec, ms.count());
    }

    std::string_view LevelToTag(const Core::ELogLevel level)
    {
        switch (level)
        {
        case Core::ELogLevel::Debug:   return "DEBUG";
        case Core::ELogLevel::Info:    return "INFO ";
        case Core::ELogLevel::Warning: return "WARN ";
        case Core::ELogLevel::Error:   return "ERROR";
        }
        return "?????";
    }

#ifdef _WIN32
    // Warning 이 노랑인 것은 콘솔 16색 API 에 주황이 없어서다.
    WORD LevelToConsoleAttributes(const Core::ELogLevel level, const WORD defaultAttributes)
    {
        switch (level)
        {
        case Core::ELogLevel::Info:    return FOREGROUND_GREEN | FOREGROUND_INTENSITY;
        case Core::ELogLevel::Warning: return FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_INTENSITY;
        case Core::ELogLevel::Error:   return FOREGROUND_RED | FOREGROUND_INTENSITY;
        default:                            return defaultAttributes;
        }
    }
#endif

    thread_local Core::Logger::Batch* t_batch = nullptr;
}

namespace Core
{
    Logger& Logger::Instance()
    {
        static Logger s_instance;
        return s_instance;
    }

    void Logger::Initialize(const std::filesystem::path& logFilePath, const ELogLevel minLevel)
    {
        std::lock_guard lock(_mutex);

        _minLevel.store(minLevel, std::memory_order_relaxed);

#ifdef _WIN32
        // 콘솔 기본 코드페이지는 CP949 라 UTF-8(/utf-8) 리터럴 한글이 깨진다.
        ::SetConsoleOutputCP(CP_UTF8);
        ::SetConsoleCP(CP_UTF8);

        CONSOLE_SCREEN_BUFFER_INFO info{};
        if (::GetConsoleScreenBufferInfo(::GetStdHandle(STD_OUTPUT_HANDLE), &info))
        {
            _defaultConsoleAttributes = info.wAttributes;
        }
#endif

        // 열린 채 open 하면 실패 표시가 남아 그 뒤 줄이 모두 사라진다.
        if (_file.is_open())
        {
            _file.close();
        }
        _file.clear();
        if (logFilePath.empty())
        {
            return;
        }
        if (!logFilePath.parent_path().empty())
        {
            std::filesystem::create_directories(logFilePath.parent_path());
        }
        _file.open(logFilePath, std::ios::app);
    }

    void Logger::Write(const ELogLevel level, const std::string_view message)
    {
        if (!IsEnabled(level))
        {
            return;
        }

        const auto line = std::format("[{}] [{}] {}", CurrentTimestamp(), LevelToTag(level), message);

        // 경고 이상은 모으지 않는다: 바로 보이고 바로 비워져야 한다.
        if (t_batch != nullptr && level < ELogLevel::Warning)
        {
            t_batch->_lines += line;
            t_batch->_lines += '\n';
            return;
        }

        std::lock_guard lock(_mutex);

#ifdef _WIN32
        const auto handle = ::GetStdHandle(STD_OUTPUT_HANDLE);
        ::SetConsoleTextAttribute(handle,
                                  LevelToConsoleAttributes(level, static_cast<WORD>(_defaultConsoleAttributes)));
        std::cout << line << '\n';
        ::SetConsoleTextAttribute(handle, static_cast<WORD>(_defaultConsoleAttributes));
#else
        std::cout << line << '\n';
#endif

        if (_file.is_open())
        {
            _file << line << '\n';

            // 경고 이상만 바로 비운다: 매 줄 flush 하면 모든 레인이 이 잠금 안에서 디스크를 기다린다.
            // 경고·오류는 프로세스가 죽어도 남아야 한다.
            if (level >= ELogLevel::Warning)
            {
                _file.flush();
            }
        }
    }

    Logger::Batch::Batch() noexcept
        : _isActive(t_batch == nullptr)
    {
        if (_isActive)
        {
            t_batch = this;
        }
    }

    // 소멸자라 던지면 terminate 다 -- 예외는 삼키고 그 줄들만 버린다.
    Logger::Batch::~Batch()
    {
        if (!_isActive)
        {
            return;
        }
        t_batch = nullptr;
        if (_lines.empty())
        {
            return;
        }
        try
        {
            auto& logger = Logger::Instance();
            std::lock_guard lock(logger._mutex);
            if (logger._file.is_open())
            {
                logger._file << _lines;
            }
            else
            {
                // 조용히 버리면 지표를 켰는데 줄이 0 개인 까닭을 찾기 어렵다. 드문 경우라 잠금을 오래 쥐어도 된다.
                std::cout << _lines;
            }
        }
        catch (...)
        {
        }
    }

    void Logger::Batch::Discard() noexcept
    {
        _lines.clear();
    }

    void Logger::Flush()
    {
        std::lock_guard lock(_mutex);
        std::cout.flush();
        if (_file.is_open())
        {
            _file.flush();
        }
    }
}
