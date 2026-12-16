#pragma once

namespace Core
{
    // 스레드별 CPU·문맥 전환은 공개 API 로 한꺼번에 못 받아 NtQuerySystemInformation 으로 읽는다.
    // 시스템 전체 목록을 받아 한 번에 수 ms 라 지표를 켰을 때만 주기마다 부른다.

    struct ThreadSample final
    {
        uint32_t threadId{};
        // id 는 곧바로 재사용되므로 id 와 이것이 둘 다 같아야 같은 스레드다
        int64_t createTime100ns{};
        std::string name;
        int64_t cpu100ns{};
        uint64_t contextSwitches{};
    };

    struct ProcessSample final
    {
        std::chrono::steady_clock::time_point at{};
        // 끝난 스레드 포함
        int64_t processCpu100ns{};
        uint64_t privateBytes{};
        std::vector<ThreadSample> threads;
    };

    struct ThreadDelta final
    {
        uint32_t threadId{};
        std::string name;
        // 100 = 한 코어
        double cpuPct{};
        uint64_t contextSwitches{};
    };

    struct ProcessDelta final
    {
        double seconds{};
        // 100 = 한 코어
        double cpuPct{};
        uint64_t privateBytes{};
        // 사이에 끝난 스레드 몫은 빠진다. 어느 표본이든 스레드 목록이 비었으면 0
        uint64_t contextSwitches{};
        // CPU 를 많이 쓴 순서
        std::vector<ThreadDelta> threads;
    };

    class ProcessSampler final
    {
    public:
        // OS 호출이 실패하면 스레드 목록이 빈 표본을 돌려준다(지표만 빠지고 서버는 그대로 돈다).
        [[nodiscard]] ProcessSample Sample();

        // 스레드는 (id, 생성 시각)으로 짝짓는다: id 만 보면 재사용된 id 의 작은 누적을 32비트 한 바퀴로 오인해 약 43억 튄다.
        // 한쪽이 실패 표본이면 스레드 줄·문맥 전환을 비운다(평생 누적이 한 회차 몫으로 튀지 않게).
        [[nodiscard]] static ProcessDelta Diff(const ProcessSample& prev, const ProcessSample& now);

        // 막 뜬 스레드는 아직 SetThreadDescription 전일 수 있어 이 기간엔 빈 이름을 캐시하지 않는다.
        static constexpr std::chrono::milliseconds kNameSettleTime{1000};

        [[nodiscard]] uint64_t NameReadCount() const noexcept { return _nameReads; }

    private:
        // 이름은 (id, 생성 시각)마다 한 번만 읽고 빈 이름도 담는다(이름 없는 ODBC·스레드풀 스레드를 매번 OpenThread 하지 않게).
        // 이번 표본에 없는 스레드는 지운다(맵이 자라지 않게).
        struct ThreadKey final
        {
            uint32_t threadId{};
            int64_t createTime100ns{};
            bool operator==(const ThreadKey&) const = default;
        };
        struct ThreadKeyHash final
        {
            // 2^64 / 황금비(곱셈 해시): 생성 시각의 아래 비트 차이를 위 비트로 퍼뜨린다
            static constexpr uint64_t kGoldenRatio64 = 0x9E3779B97F4A7C15ull;

            [[nodiscard]] size_t operator()(const ThreadKey& key) const noexcept
            {
                return std::hash<uint64_t>{}(static_cast<uint64_t>(key.createTime100ns) * kGoldenRatio64
                                             ^ key.threadId);
            }
        };
        using ThreadNameMap = std::unordered_map<ThreadKey, std::string, ThreadKeyHash>;

        // 캐시에 있으면 그 이름, 없으면 읽는다. 이번 표본에 남길 이름은 seenThreadNames 에 담는다.
        [[nodiscard]] std::string ThreadNameFor(const ThreadKey& key, int64_t now100ns, ThreadNameMap& seenThreadNames);

        ThreadNameMap _names;
        std::vector<std::byte> _queryBytes;
        uint64_t _nameReads{0};
    };
}
