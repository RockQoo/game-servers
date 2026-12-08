#include <gtest/gtest.h>

// gtest_main 대신 쓰는 이유: Core 로그를 경고 이상만 보여 테스트 출력이 묻히지 않게 한다(로그 파일 없음).
// LogTests 는 Logger 자체를 시험하므로 CORE_TESTS_OWN_LOGGER 로 초기화를 건너뛴다.
int main(int argc, char** argv)
{
    ::testing::InitGoogleTest(&argc, argv);
#ifndef CORE_TESTS_OWN_LOGGER
    Core::Logger::Instance().Initialize({}, Core::ELogLevel::Warning);
#endif
    return RUN_ALL_TESTS();
}
