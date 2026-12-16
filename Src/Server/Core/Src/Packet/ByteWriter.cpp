#include "pch.h"
#include "Server/Core/Src/Packet/ByteWriter.h"

namespace Core
{
    std::span<const std::byte> ByteWriter::Data() const
    {
        return _bytes;
    }

    std::size_t ByteWriter::Size() const
    {
        return _bytes.size();
    }

    std::size_t ByteWriter::Capacity() const
    {
        return _bytes.capacity();
    }

    bool ByteWriter::IsValid() const
    {
        return _isValid;
    }

    void ByteWriter::Clear()
    {
        // vector::clear는 capacity를 줄이지 않는다
        _bytes.clear();
        _isValid = true;
    }

    bool ByteWriter::TryWriteCount(const std::size_t count)
    {
        if (count > kMaxCount)
        {
            _isValid = false;
            return false;
        }
        *this << static_cast<uint16_t>(count);
        return _isValid;
    }

    void ByteWriter::WriteString(const void* data, const std::size_t size)
    {
        if (TryWriteCount(size))
        {
            WriteBytes(data, size);
        }
    }

    void ByteWriter::WriteCString(const char* value)
    {
        if (!_isValid || value == nullptr)
        {
            _isValid = false;
            return;
        }
        // 널 문자를 kMaxCount + 1바이트까지만 찾는다. 그보다 길면 어차피 쓸 수 없으므로 끝까지 훑지 않는다.
        // (올바른 C 문자열은 널 문자 앞에서 멈추므로 버퍼 밖을 읽지 않는다)
        auto length = std::size_t{};
        while (length <= kMaxCount && value[length] != '\0')
        {
            ++length;
        }
        // length > kMaxCount면 TryWriteCount가 실패 처리
        WriteString(value, length);
    }
}
