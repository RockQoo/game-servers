#include <gtest/gtest.h>

#include "Server/Core/Src/Base/SecureRandom.h"

namespace
{
    // 위 32비트와 아래 32비트를 다 채우는지(한 번 받은 32비트를 늘린 값이 아닌지) 본다. 64번 모두 위가 0일 확률은 2^-2048.
    TEST(SecureRandomTest, FillsBothHalvesAndDoesNotRepeat)
    {
        std::unordered_set<uint64_t> seenValues;
        bool isHighHalfUsed = false;
        for (int32_t i = 0; i < 64; ++i)
        {
            const auto value = Core::SecureRandom64();
            isHighHalfUsed = isHighHalfUsed || (value >> 32) != 0;
            seenValues.insert(value);
        }
        EXPECT_TRUE(isHighHalfUsed);
        EXPECT_EQ(seenValues.size(), 64u);
    }
}
