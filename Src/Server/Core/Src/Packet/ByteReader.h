#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <utility>

#include "Server/Core/Src/Packet/ByteTraits.h"
#include "Server/Core/Src/Base/Utf8.h"

namespace Core
{
    class ByteReader;

    template <typename T>
    concept ByteReadable = requires(T& object, ByteReader& reader) { object.Read(reader); };

    // 전제: 받은 버퍼를 복사하지 않고 가리키므로 읽는 동안 원본이 살아 있어야 한다(다른 곳엔 읽은 객체를 넘긴다).
    // 형식만 본다: 모자라거나 개수·인덱스가 틀리면 실패 표시 후 이후 읽기는 무시하고 빈 값이 된다. 끝에서 IsValid() 를 본다.
    // std::string 은 바이트 그대로(UTF-8·길이 판단은 핸들러 몫), wstring 등은 잘못된 UTF-8 이면 실패. 읽는 타입은 기본 생성 가능해야 한다.
    class ByteReader
    {
    public:
        static constexpr std::size_t kMaxCount{kByteMaxCount};

        explicit ByteReader(const std::span<const std::byte> data);

        // 판별 순서는 ByteWriter 와 같아야 한다.
        template <typename T>
        ByteReader& operator>>(T& value)
        {
            if constexpr (std::is_same_v<T, bool>)
            {
                // 0/1이 아닌 바이트를 bool에 그대로 복사하면 미정의 동작이라 uint8_t로 읽어 바꾼다.
                auto raw = uint8_t{};
                *this >> raw;
                value = (raw != 0);
            }
            else if constexpr (Primitive<T>)
            {
                if (!TryReadBytes(&value, sizeof(T)))
                {
                    value = T{};
                }
            }
            else if constexpr (IsStrongId<T>)
            {
                auto raw = typename T::ValueType{};
                *this >> raw;
                value = _isValid ? T{raw} : T{};
            }
            else if constexpr (IsByteString<T>)
            {
                ReadRawString(value);
            }
            else if constexpr (IsWideString<T>)
            {
                ReadWideString(value);
            }
            else if constexpr (IsByteStringView<T> || IsWideStringView<T> || CharArray<T> || CharPointer<T>)
            {
                static_assert(false, "문자열은 std::string(또는 wstring 등)으로 읽는다. view와 포인터는 받은 버퍼를 "
                                     "가리키게 되어 위험하다");
            }
            else if constexpr (IsOptional<T>)
            {
                ReadOptional(value);
            }
            else if constexpr (IsVariant<T>)
            {
                ReadVariant(value);
            }
            else if constexpr (std::is_same_v<T, std::monostate>)
            {
                // variant의 "빈 값". 읽을 내용이 없다.
            }
            else if constexpr (IsTupleLike<T>)
            {
                std::apply([this](auto&... elements) { ReadFields(elements...); }, value);
            }
            else if constexpr (IsDuration<T>)
            {
                auto count = typename T::rep{};
                *this >> count;
                value = T{count};
            }
            else if constexpr (IsTimePoint<T>)
            {
                auto count = typename T::rep{};
                *this >> count;
                value = T{typename T::duration{count}};
            }
            else if constexpr (ByteReadable<T>)
            {
                if constexpr (Blittable<T>)
                {
                    // 필드마다 읽은 것과 같다(ByteTraits.h Blittable)
                    if (!TryReadBytes(&value, sizeof(T)))
                    {
                        value = T{};
                    }
                }
                else
                {
                    value.Read(*this);
                }
            }
            else if constexpr (FixedArray<T>)
            {
                ReadFixedArray(value);
            }
            else if constexpr (KeyValueContainer<T>)
            {
                ReadKeyValues(value);
            }
            else if constexpr (ReadableSequence<T>)
            {
                ReadSequence(value);
            }
            else
            {
                static_assert(false, "ByteReader가 지원하지 않는 타입이다(포인터, 스마트 포인터, span 등)");
            }
            return *this;
        }

        template <typename... Ts>
        void ReadFields(Ts&... fields)
        {
            (*this >> ... >> fields);
        }

        [[nodiscard]] std::size_t Size() const;
        [[nodiscard]] std::size_t ReadPos() const;
        [[nodiscard]] bool IsValid() const;

        // ByteWriter::WriteRaw 의 반대편. 복사 없이 받은 버퍼를 가리킨다.
        [[nodiscard]] std::span<const std::byte> ReadRaw(const std::size_t size)
        {
            if (!_isValid || _data.size() - _readPos < size)
            {
                _isValid = false;
                return {};
            }
            const auto bytes = _data.subspan(_readPos, size);
            _readPos += size;
            return bytes;
        }

        [[nodiscard]] std::span<const std::byte> ReadRemaining()
        {
            return ReadRaw(_isValid ? _data.size() - _readPos : 0);
        }

    private:
        // 모든 읽기가 필드마다 여기를 지나므로 헤더에 두어 인라인한다.
        bool TryReadBytes(void* dst, const std::size_t size)
        {
            if (!_isValid || _data.size() - _readPos < size)
            {
                _isValid = false;
                return false;
            }
            std::memcpy(dst, _data.data() + _readPos, size);
            _readPos += size;
            return true;
        }
        // 남은 바이트보다 크면 실패 후 0: 원소는 최소 1바이트라 거짓 개수로 큰 메모리를 잡게 하는 패킷을 여기서 막는다.
        std::size_t ReadCount();

        template <typename S>
        void ReadRawString(S& value)
        {
            value.clear();
            // 남은 바이트 이하가 보장된다
            const auto length = ReadCount();
            value.resize(length);
            if (!TryReadBytes(value.data(), length))
            {
                value.clear();
            }
        }

        template <typename S>
        void ReadWideString(S& value)
        {
            auto utf8 = std::string{};
            ReadRawString(utf8);
            if (!_isValid || !TryDecodeUtf8(utf8, value))
            {
                _isValid = false;
                value.clear();
            }
        }

        template <typename O>
        void ReadOptional(O& value)
        {
            auto hasValue = false;
            *this >> hasValue;
            if (!hasValue)
            {
                value.reset();
                return;
            }
            auto inner = typename O::value_type{};
            *this >> inner;
            if (_isValid)
            {
                value = std::move(inner);
            }
            else
            {
                value.reset();
            }
        }

        template <typename V>
        void ReadVariant(V& value)
        {
            auto index = uint8_t{};
            *this >> index;
            if (_isValid && index >= std::variant_size_v<V>)
            {
                // 없는 대안 번호
                _isValid = false;
            }
            if (!_isValid)
            {
                value = V{};
                return;
            }
            ReadVariantAt(value, index, std::make_index_sequence<std::variant_size_v<V>>{});
        }

        // 실행 중에 정해지는 index를 컴파일 시간 대안 번호 I로 바꿔 그 타입으로 읽는다.
        template <typename V, std::size_t... I>
        void ReadVariantAt(V& value, const std::size_t index, std::index_sequence<I...>)
        {
            static_cast<void>(((index == I ? (ReadAlternative<I>(value), true) : false) || ...));
        }

        template <std::size_t I, typename V>
        void ReadAlternative(V& value)
        {
            auto alternative = std::variant_alternative_t<I, V>{};
            *this >> alternative;
            if (_isValid)
            {
                value.template emplace<I>(std::move(alternative));
            }
            else
            {
                value = V{};
            }
        }

        template <typename A>
        void ReadFixedArray(A& values)
        {
            static_assert(!IsZeroSize<std::ranges::range_value_t<A>>,
                          "크기가 0인 원소(monostate, 빈 tuple)의 배열은 지원하지 않는다");
            const auto count = ReadCount();
            if (_isValid && count != std::size(values))
            {
                _isValid = false;
            }
            if constexpr (Blittable<std::ranges::range_value_t<A>>)
            {
                if (_isValid)
                {
                    TryReadBytes(std::data(values), std::size(values) * sizeof(std::ranges::range_value_t<A>));
                }
            }
            else
            {
                for (auto& value : values)
                {
                    *this >> value;
                }
            }
            if (!_isValid)
            {
                ResetValue(values);
            }
        }

        // C 배열은 대입이 안 돼 원소마다 재귀로 비운다(다차원 포함).
        template <typename T>
        static void ResetValue(T& value)
        {
            if constexpr (std::is_bounded_array_v<T>)
            {
                for (auto& element : value)
                {
                    ResetValue(element);
                }
            }
            else
            {
                value = T{};
            }
        }

        template <typename C>
        void ReadSequence(C& values)
        {
            static_assert(!IsZeroSize<typename C::value_type>,
                          "크기가 0인 원소(monostate, 빈 tuple)의 컨테이너는 지원하지 않는다");
            using Element = typename C::value_type;
            values.clear();
            const auto count = ReadCount();
            if constexpr (Blittable<Element> && std::ranges::contiguous_range<C> && requires { values.resize(count); })
            {
                // 바이트가 모자라면 늘리기 전에 실패한다(거짓 큰 개수로 할당하지 않게).
                const auto bytes = count * sizeof(Element);
                if (!_isValid || bytes > _data.size() - _readPos)
                {
                    _isValid = false;
                    return;
                }
                values.resize(count);
                TryReadBytes(values.data(), bytes);
            }
            else
            {
                if constexpr (requires { values.reserve(count); })
                {
                    // 남은 바이트 이하로만 미리 잡는다: 원소의 메모리 크기가 선로 크기보다 커서 거짓 개수가
                    // 패킷보다 몇십 배 큰 할당을 일으키지 않게.
                    values.reserve(std::min(count, (_data.size() - _readPos) / sizeof(Element)));
                }
                for (auto i = std::size_t{}; i < count && _isValid; ++i)
                {
                    auto value = Element{};
                    *this >> value;
                    if constexpr (requires { values.emplace_back(std::move(value)); })
                    {
                        // vector, deque, list
                        values.emplace_back(std::move(value));
                    }
                    else
                    {
                        // set, unordered_set, multiset
                        values.insert(std::move(value));
                    }
                }
                if (!_isValid)
                {
                    values.clear();
                }
            }
        }

        template <typename M>
        void ReadKeyValues(M& values)
        {
            static_assert(!(IsZeroSize<typename M::key_type> && IsZeroSize<typename M::mapped_type>),
                          "키와 값이 모두 크기 0인 컨테이너는 지원하지 않는다");
            values.clear();
            const auto count = ReadCount();
            for (auto i = std::size_t{}; i < count && _isValid; ++i)
            {
                auto key = typename M::key_type{};
                auto value = typename M::mapped_type{};
                *this >> key >> value;
                // multimap도 되도록 emplace(중복 키: map은 먼저 온 값 유지)
                values.emplace(std::move(key), std::move(value));
            }
            if (!_isValid)
            {
                values.clear();
            }
        }

        std::span<const std::byte> _data{};
        std::size_t _readPos{};
        bool _isValid{true};
    };
}
