#pragma once

#include "Server/Core/Src/Packet/BinaryWriter.h"

namespace Core
{
    // 소유하지 않는(non-owning) 바이트 span(보통 패킷 페이로드) 위를 커서로 순회하며 읽는 리더
    class BinaryReader
    {
    public:
        explicit BinaryReader(const std::span<const byte> data) noexcept
            : _data(data)
        {
        }

        template <TriviallySerializable T>
        [[nodiscard]] bool Read(T& outValue) noexcept
        {
            if (_position + sizeof(T) > _data.size())
            {
                return false;
            }

            std::memcpy(&outValue, _data.data() + _position, sizeof(T));
            _position += sizeof(T);
            return true;
        }

        [[nodiscard]] bool ReadString(std::string& outText)
        {
            uint16_t length{};
            if (!Read(length) || _position + length > _data.size())
            {
                return false;
            }

            const auto* const begin = reinterpret_cast<const char*>(_data.data() + _position);
            outText.assign(begin, length);
            _position += length;
            return true;
        }

        [[nodiscard]] std::span<const byte> RemainingBytes() const noexcept
        {
            return _data.subspan(_position);
        }

        // 정확히 length바이트를 잘라서 반환하고 커서를 그만큼 전진시킨다. 길이 프리픽스가
        // 붙은 개별 필드(예: 태스크별 페이로드)를 RemainingBytes()처럼 "나머지 전부"가 아니라
        // 딱 그 필드만큼만 끊어 읽어야 할 때 쓴다.
        [[nodiscard]] std::optional<std::span<const byte>> ReadBytes(const size_t length) noexcept
        {
            if (_position + length > _data.size())
            {
                return std::nullopt;
            }

            const auto bytes = _data.subspan(_position, length);
            _position += length;
            return bytes;
        }

    private:
        std::span<const byte> _data;
        size_t _position{0};
    };
}
