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
        int64_t createTime100ns{};     // 스레드가 만들어진 시각(FILETIME). id 는 끝난 스레드의 것을 곧바로 다시 쓰므로 id 와 이것이 둘 다 같아야 같은 스레드다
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
        uint64_t contextSwitches{};    // 두 표본에 다 있는 스레드의 증가분 합 + 새로 생긴 스레드의 누적(사이에 끝난 스레드 몫은 빠진다).
                                       // 어느 표본이든 스레드 목록이 비었으면(OS 표본 실패) 0
                                       // 새로 생긴 스레드 = 앞 표본에 (id, 생성 시각)이 같은 스레드가 없다(같은 id 를 다시 받은 새 스레드 포함)
        std::vector<ThreadDelta> threads;   // CPU 를 많이 쓴 순서
    };

    class ProcessSampler final
    {
    public:
        // 지금 값. OS 호출이 실패하면 스레드 목록이 빈 표본을 돌려준다(지표만 빠지고 서버는 그대로 돈다).
        [[nodiscard]] ProcessSample Sample();

        // prev → now 의 증가분. 스레드는 (id, 생성 시각)으로 짝짓는다 -- id 만 보면 끝난 스레드의 id 를 받은 새 스레드의 작은 누적을
        // 32비트 한 바퀴로 오인해 문맥 전환이 약 43억 튄다(12-07 리뷰 C1-01). 같은 스레드에서 누적이 줄면 그때만 한 바퀴로 본다.
        // 어느 한쪽이 실패 표본(스레드 목록이 빔)이면 스레드 줄과 문맥 전환은 비운다(3차 리뷰 C1-01 -- 평생 누적이 한 회차 몫으로 튀지 않게).
        [[nodiscard]] static ProcessDelta Diff(const ProcessSample& prev, const ProcessSample& now);

        // 빈 이름을 다시 읽는 기간(스레드 생성 뒤). 막 뜬 스레드는 아직 SetThreadDescription 전일 수 있다.
        static constexpr std::chrono::milliseconds kNameSettleTime{1000};

        // 지금까지 스레드 이름을 OS 에서 읽은 횟수(OpenThread·GetThreadDescription). 캐시가 듣는지 테스트가 본다.
        [[nodiscard]] uint64_t NameReadCount() const noexcept { return _nameReads; }

    private:
        // 스레드 이름은 (id, 생성 시각)마다 한 번만 읽는다(OpenThread 를 1초마다 수십 번 하지 않게, 12-07 리뷰 C1-02).
        //   - 빈 이름도 담는다(이름이 영영 없는 ODBC·OS 스레드풀 스레드를 표본마다 다시 읽지 않게, 2차 리뷰 C1-03). 다만 생성 뒤
        //     kNameSettleTime 이 안 된 스레드의 빈 이름은 담지 않는다 -- 막 떠서 아직 SetThreadDescription 전일 수 있다(다음 표본에서 다시 읽는다)
        //   - 키에 생성 시각이 있어 같은 id 를 받은 새 스레드에 옛 이름이 붙지 않는다
        //   - 이번 표본에 없는 스레드의 이름은 지운다(스레드풀 교체가 잦아도 맵이 자라지 않는다)
        struct ThreadKey final
        {
            uint32_t threadId{};
            int64_t createTime100ns{};
            bool operator==(const ThreadKey&) const = default;
        };
        struct ThreadKeyHash final
        {
            [[nodiscard]] size_t operator()(const ThreadKey& key) const noexcept
            {
                return std::hash<uint64_t>{}(static_cast<uint64_t>(key.createTime100ns) * 0x9E3779B97F4A7C15ull ^ key.threadId);
            }
        };
        std::unordered_map<ThreadKey, std::string, ThreadKeyHash> _names;
        std::vector<std::byte> _buffer;
        uint64_t _nameReads{0};
    };
}
