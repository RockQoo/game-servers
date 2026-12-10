#pragma once

#include <string_view>

namespace Core
{
    // 지금 스레드에 디버거·덤프·ProcessSampler 가 보는 이름을 붙인다.
    // 전제: 이름이 ASCII 라 한 글자씩 넓히는 것으로 충분하다.
    void SetCurrentThreadName(std::string_view name);
}
