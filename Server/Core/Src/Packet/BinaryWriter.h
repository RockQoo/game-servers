#pragma once

namespace Core
{
    // 바이트 단위로 그대로 복사해도 안전한 타입(POD 성격, 패딩 문제 없음을 가정)인지 검사하는 concept
    template <typename T>
    concept TriviallySerializable = std::is_trivially_copyable_v<T> && std::is_standard_layout_v<T>;

    // 패킷 페이로드를 만들 때 쓰는 append-only 바이너리 라이터
    class BinaryWriter
    {
    public:
        BinaryWriter() = default;

        template <TriviallySerializable T>
        void Write(const T& value)
        {
            const auto* const bytes = reinterpret_cast<const byte*>(&value);
            _buffer.insert(_buffer.end(), bytes, bytes + sizeof(T));
        }

        // 길이(uint16) + 문자열 데이터 순서로 저장한다
        void WriteString(const std::string_view text)
        {
            Write(static_cast<uint16_t>(text.size()));
            const auto* const bytes = reinterpret_cast<const byte*>(text.data());
            _buffer.insert(_buffer.end(), bytes, bytes + text.size());
        }

        void WriteBytes(const std::span<const byte> data)
        {
            _buffer.insert(_buffer.end(), data.begin(), data.end());
        }

        [[nodiscard]] const std::vector<byte>& GetBuffer() const noexcept { return _buffer; }
        [[nodiscard]] std::vector<byte> MoveBuffer() noexcept { return std::move(_buffer); }

        // 이미 쓴 자리(offset)를 덮어쓴다. 길이 프리픽스처럼 **뒤에 쓸 내용을 다 써 봐야 아는 값**을
        // 먼저 자리만 잡아 두고 나중에 채우는 데 쓴다 -- 그 내용을 따로 버퍼에 써서 복사하지 않아도 된다.
        template <typename T> requires std::is_trivially_copyable_v<T>
        void WriteAt(const size_t offset, const T& value)
        {
            std::memcpy(_buffer.data() + offset, &value, sizeof(T));
        }
        [[nodiscard]] size_t Size() const noexcept { return _buffer.size(); }

    private:
        std::vector<byte> _buffer;
    };
}
