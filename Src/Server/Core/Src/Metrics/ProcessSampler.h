#pragma once

namespace Core
{
    // 이 프로세스의 CPU·메모리·스레드별 CPU·문맥 전환을 한 번 읽는다(부하 측정 지표 -- PerfReporter 가 주기마다 부른다).
    //
    // 스레드별 CPU 시간과 문맥 전환 수는 Windows 가 공개 API 로 한꺼번에 주지 않아 NtQuerySystemInformation(SystemProcessInformation)
    // 하나로 읽는다(작업 관리자·Process Explorer 와 같은 출처). 시스템 전체 목록을 받아 이 프로세스만 고르므로 한 번에 수 ms 다 --
    // 지표를 켰을 때 1초에 한 번만 부른다. 프로세스 CPU 는 GetProcessTimes(끝난 스레드 몫까지 들어 있다).
    //
    // 차이 계산(Diff)은 OS 를 부르지 않는 순수 함수라 테스트가 손으로 만든 표본으로 본다.

    struct ThreadSample final
    {
        uint32_t threadId{};
        std::string name;              // SetThreadDescription 으로 붙인 이름(레인 "Tick#0", "IoWorker#1" 등). 없으면 빈 문자열
        int64_t cpu100ns{};            // 커널 + 사용자 시간 누적(100ns 단위)
        uint64_t contextSwitches{};    // 누적
    };

    struct ProcessSample final
    {
        std::chrono::steady_clock::time_point at{};
        int64_t processCpu100ns{};     // 프로세스 전체 커널 + 사용자 시간 누적(끝난 스레드 포함)
        uint64_t privateBytes{};       // Private Bytes(커밋된 전용 메모리)
        std::vector<ThreadSample> threads;
    };

    struct ThreadDelta final
    {
        uint32_t threadId{};
        std::string name;
        double cpuPct{};               // 100 = 그 구간 동안 한 코어를 다 썼다
        uint64_t contextSwitches{};    // 그 구간에 늘어난 수
    };

    struct ProcessDelta final
    {
        double seconds{};              // 두 표본 사이 벽시계 시간
        double cpuPct{};               // 100 = 한 코어(코어 16개면 최대 1600)
        uint64_t privateBytes{};       // 뒤 표본 값
        uint64_t contextSwitches{};    // 두 표본에 다 있는 스레드의 증가분 합 + 새로 생긴 스레드의 누적(사이에 끝난 스레드 몫은 빠진다)
        std::vector<ThreadDelta> threads;   // CPU 를 많이 쓴 순서
    };

    class ProcessSampler final
    {
    public:
        // 지금 값. OS 호출이 실패하면 스레드 목록이 빈 표본을 돌려준다(지표만 빠지고 서버는 그대로 돈다).
        [[nodiscard]] ProcessSample Sample();

        // prev → now 의 증가분. 스레드는 id 로 짝짓는다.
        [[nodiscard]] static ProcessDelta Diff(const ProcessSample& prev, const ProcessSample& now);

    private:
        // 스레드 이름은 바뀌지 않으므로 id 마다 한 번만 읽는다(OpenThread 를 1초마다 수십 번 하지 않게).
        std::unordered_map<uint32_t, std::string> _names;
        std::vector<std::byte> _buffer;
    };
}
