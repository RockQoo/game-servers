#include "pch.h"
#include "Server/Core/Src/Base/RUID.h"

namespace Core
{
    namespace
    {
        constexpr uint64_t kMaxElapsedMs = static_cast<uint64_t>(kTimestampMask) + 1;
        constexpr uint64_t kSequenceMaskU = static_cast<uint64_t>(kSequenceMask);
        constexpr uint64_t kNodeMaskU = static_cast<uint64_t>(kNodeMask);

        [[nodiscard]] int64_t ElapsedMsSinceEpoch()
        {
            const auto now = std::chrono::system_clock::now().time_since_epoch();
            const auto unixMs = std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
            return unixMs - kEpochMs;
        }
    }

    bool RuidGenerator::TryInitialize(const uint32_t nodeId) noexcept
    {
        if (_isInitialized)
        {
            return false;
        }

        if (nodeId == kNodeIdReserved || nodeId > static_cast<uint32_t>(kNodeMask))
        {
            return false;
        }

        _nodeId = nodeId;
        _lastStamp.store(0, std::memory_order_relaxed);
        _isInitialized = true;
        return true;
    }

    RUID RuidGenerator::Next()
    {
        for (;;)
        {
            uint64_t observed = _lastStamp.load(std::memory_order_acquire);
            const uint64_t observedMs = observed >> kSequenceBits;
            const uint64_t observedSequence = observed & kSequenceMaskU;

            const auto elapsed = ElapsedMsSinceEpoch();
            if (elapsed < 0 || static_cast<uint64_t>(elapsed) >= kMaxElapsedMs)
            {
                // 조용히 넘기면 음수이거나 과거 id 와 겹치는 값이 DB 에 쌓인다.
                LOG.Error(ELogCategory::General, "RUID 시각이 표현 범위를 벗어났다")
                    .KV("ElapsedMs", elapsed).KV("MaxMs", kMaxElapsedMs);
                std::abort();
            }

            auto nextMs = static_cast<uint64_t>(elapsed);
            uint64_t nextSequence = 0;

            if (nextMs < observedMs)
            {
                // 시계 역행(NTP·VM 복원): 그대로 쓰면 id 가 겹치므로 마지막 발급 시각을 하한으로 둔다
                // -- 중복 대신 정체, Health 로 관측한다.
                RecordRollback(static_cast<int64_t>(observedMs - nextMs));
            }

            if (nextMs <= observedMs)
            {
                nextMs = observedMs;
                nextSequence = observedSequence + 1;

                if (nextSequence > kSequenceMaskU)
                {
                    _sequenceExhausted.fetch_add(1, std::memory_order_relaxed);
                    std::this_thread::yield();
                    continue;
                }
            }

            const uint64_t desired = (nextMs << kSequenceBits) | nextSequence;
            if (!_lastStamp.compare_exchange_weak(observed, desired,
                                                  std::memory_order_acq_rel,
                                                  std::memory_order_acquire))
            {
                continue;
            }

            const uint64_t assembled = (nextMs << (kNodeBits + kSequenceBits))
                                     | ((static_cast<uint64_t>(_nodeId) & kNodeMaskU) << kSequenceBits)
                                     | nextSequence;

            return static_cast<RUID>(assembled);
        }
    }

    RuidGenerator::Health RuidGenerator::GetHealth() const noexcept
    {
        return Health{
            .clockRollbackCount = _rollbackCount.load(std::memory_order_relaxed),
            .maxRollbackMs = _maxRollbackMs.load(std::memory_order_relaxed),
            .sequenceExhaustedCount = _sequenceExhausted.load(std::memory_order_relaxed),
        };
    }

    void RuidGenerator::RecordRollback(const int64_t backwardMs) noexcept
    {
        _rollbackCount.fetch_add(1, std::memory_order_relaxed);

        auto current = _maxRollbackMs.load(std::memory_order_relaxed);
        while (backwardMs > current
            && !_maxRollbackMs.compare_exchange_weak(current, backwardMs, std::memory_order_relaxed))
        {
        }
    }

    RuidGenerator& Ruid::Generator() noexcept
    {
        static RuidGenerator s_generator;
        return s_generator;
    }

    void Ruid::Init(const uint32_t nodeId)
    {
        if (nodeId == kNodeIdReserved)
        {
            // 허용하면 Init 을 안 부른 프로세스와 구분되지 않아 중복 발급이 조용히 섞인다.
            LOG.Error(ELogCategory::General, "RUID 노드 번호 0은 예약값이다").KV("NodeId", nodeId);
            std::abort();
        }

        if (nodeId > static_cast<uint32_t>(kNodeMask))
        {
            // 10비트를 넘으면 밀리초 칸으로 넘쳐 시각이 미래로 튄다.
            LOG.Error(ELogCategory::General, "RUID 노드 번호가 비트 폭을 넘는다")
                .KV("NodeId", nodeId).KV("Max", kNodeMask);
            std::abort();
        }

        if (!Generator().TryInitialize(nodeId))
        {
            // 두 번째 호출: 시퀀스가 리셋되면 이미 나간 값을 다시 내준다.
            LOG.Error(ELogCategory::General, "RUID 생성기를 두 번 초기화했다")
                .KV("NodeId", nodeId).KV("Current", Generator().NodeId());
            std::abort();
        }

        LOG.Info(ELogCategory::General, "RUID 생성기 초기화").KV("NodeId", nodeId);
    }

    bool Ruid::IsInitialized() noexcept
    {
        return Generator().IsInitialized();
    }

    uint32_t Ruid::NodeId() noexcept
    {
        return Generator().NodeId();
    }

    RUID Ruid::Create()
    {
        // Init 을 빠뜨리면 노드 0 으로 발급돼 다른 프로세스와 조용히 겹친다.
        if (!Generator().IsInitialized())
        {
            LOG.Error(ELogCategory::General, "RUID 생성기를 초기화하지 않고 발급을 시도했다");
            std::abort();
        }

        return Generator().Next();
    }

    Ruid::Health Ruid::GetHealth() noexcept
    {
        return Generator().GetHealth();
    }

    std::string Ruid::Describe(const RUID id)
    {
        const std::chrono::sys_time<std::chrono::milliseconds> when{
            std::chrono::milliseconds{TimestampMsOf(id)}};

        return std::format("{:>20} | {:%F %T} | node={:<4} | seq={:<5}",
                           id, when, NodeIdOf(id), SequenceOf(id));
    }
}
