#include "pch.h"
#include "Server/Core/Src/Pipeline/MessageProducer.h"

namespace
{
    // 레인 스레드에 이름을 붙인다. **디버거가 보는 이름**이라 Visual Studio의 [스레드]/
    // [병렬 스택] 창과 덤프에 `Basic#3`처럼 뜬다.
    // 스레드와 레인이 1:1 이라 `Basic#3`이 곧 3번 레인의 주인이다.
    //
    // 이름이 ASCII라 단순 확장으로 충분하다(레인 이름은 EProducerType의 영문 이름이다).
    void ApplyThreadName(const std::string& name)
    {
        const std::wstring wide(name.begin(), name.end());
        ::SetThreadDescription(::GetCurrentThread(), wide.c_str());
    }
}

namespace Core
{
    void LaneSet::SetThreadName(const std::string& name) { ApplyThreadName(name); }
}
