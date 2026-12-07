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
        // 로그 파일을 연다. 프로세스 시작 시 한 번만 호출하면 된다(다시 부르면 앞 파일을 닫고 새로 연다 -- 테스트가 레벨·파일을 바꿀 때).
        void Initialize(const std::filesystem::path& logFilePath, const ELogLevel minLevel = ELogLevel::Debug);

        void Write(const ELogLevel level, const std::string_view message);

        // 버퍼에 남은 줄(Info/Debug)을 파일로 내보낸다. 크래시 덤프를 쓴 뒤(CrashDump 의 afterCrash) 부른다.
        void Flush();

        // 이 레벨이 기록되는가. LogEntry 가 만들어질 때 묻는다 -- 꺼진 레벨이면 문자열을 아예 만들지 않는다.
        [[nodiscard]] bool IsEnabled(const ELogLevel level) const noexcept
        {
            return level >= _minLevel.load(std::memory_order_relaxed);
        }

        // 이 객체가 사는 동안 **이 스레드의** Info·Debug 줄을 모았다가, 끝날 때 잠금 한 번에 파일로 쓴다(경고 이상은 모으지 않고 바로 쓴다).
        // 부하 지표 회차([Perf] 줄 수십 개, Core::PerfReporter)가 쓴다 -- 줄마다 잠금을 잡고 콘솔에 쓰면 같은 잠금으로 로그를 남기는
        // 레인이 회차마다 기다린다(12-07 2차 리뷰 C1-02, LogTests DISABLED_PerfRoundContentionBench). 콘솔에는 쓰지 않는다:
        // 콘솔 쓰기는 줄마다 수백 us 라 한 번에 몰아 쓰면 그동안 잠금을 오래 쥔다(숫자는 Docs/perf-metrics.html 5절). 파일이 없을 때만(빈 경로·열기 실패)
        // 모은 줄을 콘솔로 쓴다 -- 조용히 버리지 않게(12-07 4차 리뷰 C1-06).
        // 한 스레드에 하나만 산다(안에서 또 만들면 바깥 것이 계속 모은다). Discard 는 모은 줄을 버린다(첫 회차 기준점, 리뷰 C1-01).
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

            bool _active{false};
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
