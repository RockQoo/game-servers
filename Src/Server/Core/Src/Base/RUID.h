#pragma once

#include "Server/Core/Src/Base/BasicTypes.h"

namespace Core
{
    // 전 서버에서 유일한 id, Snowflake 방식(시각 41 | 노드 10 | 순번 12). GUID 가 아니라 int64 인 이유: SQL Server 에 UNSIGNED BIGINT 가
    // 없어 부호 있는 타입이어야 경계마다 캐스팅이 없고, 시각이 앞이라 클러스터드 인덱스에
    // append-only 로 삽입된다(무작위 GUID 는 페이지 분할). 63비트만 써서 음수가 없다.
    using RUID = int64_t;

    // 0 은 "시각 0 + 노드 0 + 시퀀스 0"이라는 유효한 조합이라 센티넬로 쓸 수 없다.
    inline constexpr RUID kInvalidRUID = -1;

    // bit 62~22 밀리초(41비트, 약 69.7년) | 21~12 노드(10비트) | 11~0 시퀀스(12비트, 4096/ms).
    inline constexpr int32_t kTimestampBits = 41;
    inline constexpr int32_t kNodeBits = 10;
    inline constexpr int32_t kSequenceBits = 12;

    static_assert(kTimestampBits + kNodeBits + kSequenceBits == std::numeric_limits<RUID>::digits,
                  "부호 비트 하나는 비워둬야 음수가 나오지 않는다");

    inline constexpr int64_t kSequenceMask = (int64_t{1} << kSequenceBits) - 1;
    inline constexpr int64_t kNodeMask = (int64_t{1} << kNodeBits) - 1;
    inline constexpr int64_t kTimestampMask = (int64_t{1} << kTimestampBits) - 1;

    // 2026-01-01T00:00:00Z. 바꾸지 않는다: 뒤로 옮기면 새 id 가 기존 id 보다 작아져 시간순이 뒤집힌다.
    // 1970 기준이면 41비트 중 56년치를 이미 써 13년만 남는다(여기서 세면 2095년까지).
    inline constexpr int64_t kEpochMs = 1767225600000;

    // 0 은 초기화를 빠뜨린 프로세스를 잡기 위한 예약값. 대역 배정은 Common/Src/NodeId.h.
    inline constexpr uint32_t kNodeIdReserved = 0;

    // 인스턴스 하나 = 노드 하나. 평소엔 아래 Ruid 를 쓰고 직접 만드는 것은 테스트뿐이다.
    // Next() 는 어느 스레드에서든 동시에 불러도 된다(CAS 하나, 잠금 없음).
    class RuidGenerator
    {
    public:
        // 시계 역행 때 중복 대신 정체를 택하므로, 조용히 느려지지 않게 횟수를 밖으로 낸다.
        struct Health
        {
            // 시계 역행을 감지한 횟수(CAS 재시도마다 센다)
            int64_t clockRollbackCount{};
            // 그중 가장 크게 뒤로 간 폭(ms)
            int64_t maxRollbackMs{};
            // 한 밀리초의 시퀀스를 다 써서 대기한 횟수
            int64_t sequenceExhaustedCount{};
        };

        // 한 번만 성공한다: 재초기화하면 _lastStamp 가 리셋돼 이미 나간 id 를 다시 발급한다.
        [[nodiscard]] bool TryInitialize(const uint32_t nodeId) noexcept;

        [[nodiscard]] bool IsInitialized() const noexcept { return _isInitialized; }
        [[nodiscard]] uint32_t NodeId() const noexcept { return _nodeId; }

        [[nodiscard]] RUID Next();
        [[nodiscard]] Health GetHealth() const noexcept;

    private:
        void RecordRollback(const int64_t backwardMs) noexcept;

        // (밀리초 << kSequenceBits | 시퀀스): 한 워드여야 CAS 하나로 둘을 함께 갱신한다.
        std::atomic<uint64_t> _lastStamp{0};
        uint32_t _nodeId{0};
        bool _isInitialized{false};

        std::atomic<int64_t> _rollbackCount{0};
        std::atomic<int64_t> _maxRollbackMs{0};
        std::atomic<int64_t> _sequenceExhausted{0};
    };

    static_assert(std::atomic<uint64_t>::is_always_lock_free,
                  "CAS가 lock-free가 아니면 락을 피한 의미가 없다");

    // 기동 때 Init 한 번, 이후 어느 스레드에서든 Create. 타입 RUID(int64)와 이 클래스 Ruid 는 다르다.
    class Ruid final
    {
    public:
        // 인스턴스로 만들지 않는다. 필요하면 RuidGenerator를 쓴다.
        Ruid() = delete;

        using Health = RuidGenerator::Health;

        // 예약값·범위 초과·두 번째 호출이면 중단한다: 잘못 발급된 id 는 DB 에 영구히 남는다.
        static void Init(const uint32_t nodeId);

        [[nodiscard]] static bool IsInitialized() noexcept;
        [[nodiscard]] static uint32_t NodeId() noexcept;

        [[nodiscard]] static RUID Create();
        [[nodiscard]] static Health GetHealth() noexcept;

        [[nodiscard]] static constexpr int64_t TimestampMsOf(const RUID id) noexcept
        {
            return ((id >> (kNodeBits + kSequenceBits)) & kTimestampMask) + kEpochMs;
        }
        [[nodiscard]] static constexpr uint32_t NodeIdOf(const RUID id) noexcept
        {
            return static_cast<uint32_t>((id >> kSequenceBits) & kNodeMask);
        }
        [[nodiscard]] static constexpr int64_t SequenceOf(const RUID id) noexcept
        {
            return id & kSequenceMask;
        }

        // "225090439823233024 | 2026-09-14 03:09:02.832 | node=1 | seq=0"
        [[nodiscard]] static std::string Describe(const RUID id);

    private:
        [[nodiscard]] static RuidGenerator& Generator() noexcept;
    };
}
