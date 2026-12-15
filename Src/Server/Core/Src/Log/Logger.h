#pragma once

#include "Server/Core/Src/Log/LogLevel.h"

namespace Core
{
    // 어느 스레드에서든 부를 수 있다(_mutex 로 출력을 직렬화).
    class Logger
    {
    public:
        [[nodiscard]] static Logger& Instance();

        // 프로세스 시작 때 한 번. 다시 부르면 앞 파일을 닫고 새로 연다(테스트용).
        void Initialize(const std::filesystem::path& logFilePath, const ELogLevel minLevel = ELogLevel::Debug);

        void Write(const ELogLevel level, const std::string_view message);

        // Info/Debug 는 버퍼에 남아 있을 수 있어 크래시 덤프 뒤에 부른다.
        void Flush();

        [[nodiscard]] bool IsEnabled(const ELogLevel level) const noexcept
        {
            return level >= _minLevel.load(std::memory_order_relaxed);
        }

        // 이 스레드의 Info·Debug 줄을 모았다가 잠금 한 번에 파일에만 쓴다(줄마다 잠금이면 같은 잠금을 쓰는 레인이 기다린다).
        // 콘솔은 줄마다 수백 us 라 몰아 쓰면 잠금을 오래 쥔다 -- 파일이 없을 때만 콘솔로 쓴다(조용히 버리지 않게).
        // 한 스레드에 하나만 산다(안에서 또 만들면 바깥 것이 계속 모은다). 자세히: Docs/perf-metrics.html
        class Batch final
        {
        public:
            Batch() noexcept;
            ~Batch();

            Batch(const Batch&) = delete;
            Batch& operator=(const Batch&) = delete;
            Batch(Batch&&) = delete;
            Batch& operator=(Batch&&) = delete;

            void Discard() noexcept;

        private:
            friend class Logger;

            bool _isActive{false};
            std::string _lines;
        };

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
