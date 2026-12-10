#include "pch.h"
#include "Server/Core/Src/Thread/ThreadName.h"

namespace Core
{
    void SetCurrentThreadName(const std::string_view name)
    {
        const std::wstring wide(name.begin(), name.end());
        ::SetThreadDescription(::GetCurrentThread(), wide.c_str());
    }
}
