#pragma once

#include "Server/Core/Src/Log/LogLevel.h"

namespace Core
{
    // 프로세스 전역 싱글턴. 콘솔(레벨별 색상)과 파일에 동시에 기록한다. I/O 스레드/존 워커
    // 스레드 등 여러 스레드에서 동시에 호출되므로 _mutex로 출력을 직렬화한다 (레인 어피니티로 보호되는
    // 콘텐츠 상태와 달리, 로그는 스레드 어피니티가 없는 전역 자원이라 락이 필요하다).
    class Logger
    {
    public:
        [[nodiscard]] static Logger& Instance();

        // 콘솔 코드페이지를 UTF-8로 맞추고(한글 로그가 CP949로 오인식되어 깨지는 문제 방지),
        // 로그 파일을 연다. 프로세스 시작 시 한 번만 호출하면 된다.
        void Initialize(const std::filesystem::path& logFilePath, const ELogLevel minLevel = ELogLevel::Debug);

        void Write(const ELogLevel level, const std::string_view message);

        // 버퍼에 남은 줄(Info/Debug)을 파일로 내보낸다. 크래시 덤프를 쓴 뒤(CrashDump 의 afterCrash) 부른다.
        void Flush();

        // 이 레벨이 기록되는가. LogEntry 가 만들어질 때 묻는다 -- 꺼진 레벨이면 문자열을 아예 만들지 않는다.
        [[nodiscard]] bool IsEnabled(const ELogLevel level) const noexcept
        {
            return level >= _minLevel.load(std::memory_order_relaxed);
        }

    private:
        Logger() = default;
        ~Logger() = default;

        Logger(const Logger&) = delete;
        Logger& operator=(const Logger&) = delete;

        std::mutex _mutex;
        std::ofstream _file;
        std::atomic<ELogLevel> _minLevel{ELogLevel::Debug};
        uint16_t _defaultConsoleAttributes{0};
    };
}
