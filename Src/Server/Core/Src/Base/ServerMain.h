#pragma once

namespace Core
{
    // 서버 main 의 공통 뼈대: 로거(Info) -> 크래시 덤프 -> body. body 가 던진 예외는 "치명적 오류" 로그 뒤 종료 코드 1.
    // body 의 반환값이 종료 코드다. 로그 파일 이름을 인자로 정하는 서버(Zone)는 인자 해석을 이 함수 앞에서 한다.
    [[nodiscard]] int32_t RunServerMain(const std::filesystem::path& logFilePath, const std::function<int32_t()>& body);
}
