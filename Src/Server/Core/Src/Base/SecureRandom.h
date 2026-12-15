#pragma once

namespace Core
{
    // 추측되면 안 되는 값(로그인 토큰)에 쓴다. 매번 OS 난수에서 받는다(MSVC 의 random_device = rand_s = OS 암호 난수).
    // 함정: random_device 한 번(32비트)을 씨앗으로 mt19937_64 를 돌리면 뽑은 값 전체가 씨앗 2^32 개 중 하나로 정해진다.
    [[nodiscard]] inline uint64_t SecureRandom64()
    {
        constexpr auto kDrawBits = std::numeric_limits<std::random_device::result_type>::digits;
        std::random_device device;
        const uint64_t high = device();
        return (high << kDrawBits) | device();
    }
}
