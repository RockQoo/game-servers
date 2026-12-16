#pragma once

#include "Server/Core/Src/Metrics/PerfReporter.h"
#include "Server/Core/Src/Timer/RepeatingTimer.h"

namespace Core
{
    // [Perf] 지표와 주기 통계 중 하나만 띄운다: 둘이 같은 히스토그램·송신 최고치를 비우며 읽어 서로 구간을 빼앗는다.
    // 콜백이 부르는 App 멤버보다 뒤에 선언한다(소멸이 지표 스레드·타이머를 먼저 멈춘다).
    class ServerMetrics final
    {
    public:
        // 레인·연결보다 먼저 부른다: 레인은 시작할 때 켜짐 표시를 한 번 읽고, 할당 계수기는 켠 뒤부터 센다.
        void Enable(const std::chrono::milliseconds perfInterval, const bool shouldCountAllocs);

        // perfInterval 이 0 보다 커서 [Perf] 지표를 켰나.
        [[nodiscard]] bool IsPerfEnabled() const noexcept;

        // 레인이 돈 뒤에 부른다. 지표를 껐으면 statsInterval 이 0 보다 클 때만 onStats 타이머를 만든다
        // (RepeatingTimer 는 0 주기를 거절한다).
        void Start(PerfReporter::Callback onPerf, const std::chrono::milliseconds statsInterval = {},
                   RepeatingTimer::Callback onStats = {});

        // 일을 주는 쪽을 먼저 세울 때 부른다. 여러 번 불러도 된다.
        void Stop();

    private:
        std::chrono::milliseconds _perfInterval{};
        PerfReporter::UPtr _perfReporter;
        RepeatingTimer::UPtr _statsTimer;
    };
}
