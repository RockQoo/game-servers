#include <gtest/gtest.h>

// Core 테스트 실행 파일 공통 main. gtest_main 대신 쓰는 이유: Core 코드가 남기는 로그를 경고 이상만 보이게 해서
// 테스트 출력이 묻히지 않게 한다. 로그 파일은 만들지 않는다(빈 경로).
//
// LogTests 는 Logger 자체를 시험하므로 여기서 초기화하지 않는다(CORE_TESTS_OWN_LOGGER). Logger 는 프로세스에 하나라
// 두 번 초기화하면 두 번째 파일이 열리지 않는다.
int main(int argc, char** argv)
{
    ::testing::InitGoogleTest(&argc, argv);
#ifndef CORE_TESTS_OWN_LOGGER
    Core::Logger::Instance().Initialize({}, Core::ELogLevel::Warning);
#endif
    return RUN_ALL_TESTS();
}
