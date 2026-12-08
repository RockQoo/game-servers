#pragma once

// 바뀔 일이 없는 표준 타입 재노출이라 "Core 헤더는 PCH에 넣지 않는다"의 예외로 pch.h가 include한다.
using std::byte;
using std::size_t;

using std::int8_t;
using std::int16_t;
using std::int32_t;
using std::int64_t;

using std::uint8_t;
using std::uint16_t;
using std::uint32_t;
using std::uint64_t;
