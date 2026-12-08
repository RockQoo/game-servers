#pragma once

#include "Server/Core/Src/Base/CoreErrorCode.h"

namespace Core
{
    // what() 문자열을 파싱하지 않게 종류는 ECoreErrorCode 로 따로 든다.
    class CoreException : public std::runtime_error
    {
    public:
        CoreException(const ECoreErrorCode code, std::string message)
            : std::runtime_error(std::move(message))
            , _code(code)
        {
        }

        [[nodiscard]] ECoreErrorCode Code() const noexcept { return _code; }

    private:
        ECoreErrorCode _code;
    };
}
