#pragma once

#include "Server/Core/Src/Base/BasicTypes.h"

namespace Core
{
    // ownerId 는 큐에 넣는 순간 정해져야 레인이 정해진다(아무 레인에서 파싱하면 남의 주인 데이터를 만지는 셈).
    // 그래서 I/O 스레드에서 정수 하나만 읽고 실제 해석은 배정된 레인에서 한다.
    template <typename T>
    [[nodiscard]] std::optional<uint64_t> PeekOwnerId(const std::span<const byte> payloadBytes, const size_t offset = 0)
    {
        if (payloadBytes.size() < offset + sizeof(T))
        {
            return std::nullopt;
        }

        T value{};
        std::memcpy(&value, payloadBytes.data() + offset, sizeof(T));
        return static_cast<uint64_t>(value);
    }
}
