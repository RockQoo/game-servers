#include "pch.h"
#include "Server/Core/Src/Packet/ByteReader.h"

namespace Core
{
    ByteReader::ByteReader(const std::span<const std::byte> data) : _data{data}
    {
    }

    std::size_t ByteReader::Size() const
    {
        return _data.size();
    }

    std::size_t ByteReader::ReadPos() const
    {
        return _readPos;
    }

    bool ByteReader::IsValid() const
    {
        return _isValid;
    }

    std::size_t ByteReader::ReadCount()
    {
        auto count = uint16_t{};
        *this >> count;
        if (count > _data.size() - _readPos)
        {
            _isValid = false;
            return 0;
        }
        return count;
    }
}
