#pragma once

// `--dbcheck`: 서버를 띄우지 않고 DB 연결만 확인한다. 서버 로그로는 ODBC·드라이버 이름·비밀번호 해시 형식 중
// 무엇이 문제인지 가리기 어려워 셋만 따로 본다.
[[nodiscard]] int32_t RunDbCheck(const std::string& connectionString);
