#include "pch.h"
#include "Server/Core/Src/Packet/ByteWriter.h"

namespace Core
{
    std::span<const std::byte> ByteWriter::Data() const
    {
        return _buffer;
    }

    std::size_t ByteWriter::Size() const
    {
        return _buffer.size();
    }

    std::size_t ByteWriter::Capacity() const
    {
        return _buffer.capacity();
    }

    bool ByteWriter::IsValid() const
    {
        return _valid;
    }

    void ByteWriter::Clear()
    {
        _buffer.clear(); // vector::clear는 capacity를 줄이지 않는다
        _valid = true;
    }

    bool ByteWriter::WriteCount(const std::size_t count)
    {
        if (count > kMaxCount)
        {
            _valid = false;
            return false;
        }
        *this << static_cast<uint16_t>(count);
        return _valid;
    }

    void ByteWriter::WriteString(const void* data, const std::size_t size)
    {
        if (WriteCount(size))
        {
            WriteBytes(data, size);
        }
    }

    void ByteWriter::WriteCString(const char* value)
    {
        if (!_valid || value == nullptr)
        {
            _valid = false;
            return;
        }
        // 널 문자를 kMaxCount + 1바이트까지만 찾는다. 그보다 길면 어차피 쓸 수 없으므로 끝까지 훑지 않는다.
        // (올바른 C 문자열은 널 문자 앞에서 멈추므로 버퍼 밖을 읽지 않는다)
        auto length = std::size_t{};
        while (length <= kMaxCount && value[length] != '\0')
        {
            ++length;
        }
        WriteString(value, length); // length > kMaxCount면 WriteCount가 실패 처리
    }
} // namespace Core
