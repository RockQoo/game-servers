#pragma once

namespace Core
{
    // 일반 enum 은 uint8_t 가 기본이지만 에러 코드는 늘어날 것이라 int32_t.
    enum class ECoreErrorCode : int32_t
    {
        Success = 0,

        InvalidArgument,        // 생성자/함수에 전달된 인자가 유효 범위를 벗어남
        PacketTooLarge,         // 패킷 본문 크기가 연결의 상한(PacketLimits)을 초과함
        SystemError,            // OS API(소켓·완료 포트·스레드풀) 호출 실패. 메시지에 GetLastError 값을 싣는다
    };
}
