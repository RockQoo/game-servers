#pragma once

// 형식 "반복횟수.솔트(base64).해시(base64)"(players.sql): 횟수를 값에 넣어 두면 나중에 올려도 전체 마이그레이션 없이
// 로그인 때 하나씩 다시 해싱할 수 있다. PBKDF2-HMAC-SHA256 을 CNG 로(외부 암호 라이브러리 없이) 계산하고,
// 시드 스크립트(PowerShell, .NET Rfc2898DeriveBytes)가 만든 해시와 같은 값을 내야 한다.
// 전송은 평문이다: 실서비스라면 TLS 가 전제다(알고 범위 밖으로 둔다).
[[nodiscard]] bool IsPasswordCorrect(const std::string& password, const std::string& storedHash);

// 솔트는 호출마다 새 난수다(seed.sql 이 고정한 것은 T-SQL 로 대량 생성하느라 어쩔 수 없었던 것).
// 실패하면 빈 문자열: 부르는 쪽은 DB 에 넣지 말고 로그인 실패로 끊는다(빈 해시가 저장되면 영원히 로그인 못 한다).
[[nodiscard]] std::string HashPassword(const std::string& password);
