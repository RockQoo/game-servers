#pragma once

#include "Server/Core/Src/Network/SessionId.h"

namespace Core
{
    // 세션 송신 큐 적체의 프로세스 전체 합. 세션 송신 버퍼는 밖에서 안 보여 "수신이 밀렸나 송신이 밀렸나"를 가르려고 둔다.
    // 잠금 없이 여러 io 스레드가 동시에 갱신하므로 RMW(fetch_add)가 필요하다.
    // 전역인 이유: 관측용 값 때문에 Listener/Connector → Session 생성자 네 개를 바꾸지 않으려고(소유하는 것이 없어 수명 문제 없음).
    class SendStats final
    {
    public:
        [[nodiscard]] static SendStats& Instance()
        {
            static SendStats s_instance;
            return s_instance;
        }

        SendStats(const SendStats&) = delete;
        SendStats& operator=(const SendStats&) = delete;

        // queueDepth 는 넣고 난 뒤의 큐 길이다.
        void OnEnqueue(const SessionId sessionId, const size_t queueDepth, const size_t frameBytes) noexcept
        {
            _pendingFrames.fetch_add(1, std::memory_order_relaxed);
            _pendingBytes.fetch_add(frameBytes, std::memory_order_relaxed);

            RaisePeak(sessionId, static_cast<uint64_t>(queueDepth));
        }

        void OnSent(const size_t frameCount, const size_t frameBytes) noexcept
        {
            _pendingFrames.fetch_sub(frameCount, std::memory_order_relaxed);
            _pendingBytes.fetch_sub(frameBytes, std::memory_order_relaxed);
        }

        // 못 보내고 버려진 몫. 빼지 않으면 카운터가 영영 안 내려간다.
        void OnDropped(const size_t frameCount, const size_t frameBytes) noexcept
        {
            if (frameCount == 0)
            {
                return;
            }
            _pendingFrames.fetch_sub(frameCount, std::memory_order_relaxed);
            _pendingBytes.fetch_sub(frameBytes, std::memory_order_relaxed);
        }

        struct Snapshot final
        {
            uint64_t pendingFrames{};
            uint64_t pendingBytes{};
            // 지난 Take 이후 한 세션의 최대 큐 길이
            uint64_t peakDepth{};
            SessionId peakSessionId{};

            [[nodiscard]] bool IsIdle() const noexcept { return pendingFrames == 0 && peakDepth == 0; }
        };

        // 종료 때 "보낼 것을 다 보냈나"를 본다(최고치는 건드리지 않는다).
        [[nodiscard]] uint64_t PendingFrames() const noexcept
        {
            return _pendingFrames.load(std::memory_order_relaxed);
        }

        // 최고치는 읽으며 0으로 되돌린다: 누적 최고치는 한 번 튄 뒤로 그 값만 보여 쓸모없다.
        [[nodiscard]] Snapshot Take() noexcept
        {
            Snapshot snapshot{};
            snapshot.pendingFrames = _pendingFrames.load(std::memory_order_relaxed);
            snapshot.pendingBytes = _pendingBytes.load(std::memory_order_relaxed);
            snapshot.peakDepth = _peakDepth.exchange(0, std::memory_order_relaxed);
            snapshot.peakSessionId = _peakSessionId.load(std::memory_order_relaxed);
            return snapshot;
        }

    private:
        SendStats() = default;

        void RaisePeak(const SessionId sessionId, const uint64_t depth) noexcept
        {
            auto previous = _peakDepth.load(std::memory_order_relaxed);
            while (depth > previous)
            {
                if (_peakDepth.compare_exchange_weak(previous, depth, std::memory_order_relaxed))
                {
                    // 두 세션이 동시에 갱신하면 id 만 어긋날 수 있다. 힌트 용도라 감수한다
                    // (SessionId 가 64비트라 깊이와 한 워드에 넣을 수 없다).
                    _peakSessionId.store(sessionId, std::memory_order_relaxed);
                    break;
                }
            }
        }

        std::atomic<uint64_t> _pendingFrames{0};
        std::atomic<uint64_t> _pendingBytes{0};
        std::atomic<uint64_t> _peakDepth{0};
        std::atomic<SessionId> _peakSessionId{0};
    };
}
