#include "pch.h"
#include "Server/Core/Src/Pipeline/MessageProducer.h"

namespace
{
    // 전제: 이름이 ASCII(EProducerType 영문 이름)라 단순 확장으로 충분하다.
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
