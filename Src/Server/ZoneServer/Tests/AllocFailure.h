#pragma once

// ZoneTests 공용 도구: 이 스레드의 다음 할당을 정한 수만큼 std::bad_alloc 으로 실패시킨다(리뷰 C1-01, 2026-12-07).
// "메모리가 정말 모자라면 예외를 잡은 뒤 로그 줄을 만드는 할당도 실패한다"를 흉내 내려고 둔다. 전역 operator new 를
// 이 테스트 실행 파일에서만 바꿔(AllocFailure.cpp) 스레드마다 센다 -- 다른 스레드와 다른 테스트에는 닿지 않는다.
namespace TestSupport
{
    // 이 스레드의 다음 할당 skip 번은 통과시키고 그다음 count 번은 실패시킨다.
    void FailAllocations(int skip, int count) noexcept;

    // 아직 실패시키지 않은 수(주입한 실패가 실제로 쓰였는지 단언할 때). 0 이면 다 쓰였다.
    [[nodiscard]] int PendingAllocationFailures() noexcept;

    // 남은 주입을 지운다.
    void StopFailingAllocations() noexcept;

    // 스코프를 벗어나면 남은 주입을 지운다(단언 실패로 빠져나가도 다음 테스트에 남지 않게).
    struct AllocFailureReset
    {
        AllocFailureReset() = default;
        ~AllocFailureReset() { StopFailingAllocations(); }

        AllocFailureReset(const AllocFailureReset&) = delete;
        AllocFailureReset& operator=(const AllocFailureReset&) = delete;
        AllocFailureReset(AllocFailureReset&&) = delete;
        AllocFailureReset& operator=(AllocFailureReset&&) = delete;
    };
}
