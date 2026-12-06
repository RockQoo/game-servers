#pragma once

// Common::EErrorCode(콘텐츠 처리 결과 코드, 콘텐츠별 100 단위 대역)는 Shared/Schema/error.yml 이 원본이고 Gen/Error.h 로 생성된다.
// 클라이언트 C# 의 ErrorCode 도 같은 원본이다. 코드를 늘리거나 고칠 때는 yml 을 고치고 Scripts/codegen.ps1 을 돌린 뒤 구현한다.
// 전역 노출(`using Common::EErrorCode;`)도 생성물에 있다. 이 헤더는 기존 include 자리를 지키려고 남겼다.
#include "Server/Common/Gen/Error.h"
