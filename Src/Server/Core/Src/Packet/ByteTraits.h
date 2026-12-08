#pragma once

#include <array>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>

#include "Server/Core/Src/Base/StrongId.h"

// ByteWriter·ByteReader 공용 형식(리틀 엔디안, 길이·개수 uint16):
//   bool 1바이트 0/1 | 정수·실수·enum·StrongId 크기 그대로 | 문자열 길이 + UTF-8(와이드는 UTF-8로 바꿈,
//   std::string 은 검사 없이 바이트 그대로 -- UTF-8 검사는 핸들러 몫) | optional bool + 값 | variant uint8 인덱스 + 값
//   pair·tuple 순서대로 | chrono 틱 수(rep) | 고정 배열 개수 + 원소(개수 다르면 읽기 실패)
//   컨테이너 개수 + 원소(map 은 키, 값) | 클래스 SERIALIZE_FIELDS 순서
namespace Core
{
    static_assert(std::endian::native == std::endian::little, "ByteWriter/Reader는 리틀 엔디안 CPU만 지원한다");

    inline constexpr std::size_t kByteMaxCount{std::numeric_limits<uint16_t>::max()};

    // bool 도 여기 들어가므로 쓰는 쪽은 bool 을 먼저 따로 잡는다.
    template <typename T>
    concept Primitive = std::is_arithmetic_v<T> || std::is_enum_v<T>;

    template <typename T>
    inline constexpr bool IsStrongId = false;
    template <typename TTag, typename TValue, TValue kInvalidValue>
    inline constexpr bool IsStrongId<StrongId<TTag, TValue, kInvalidValue>> = true;

    template <typename C>
    concept ByteChar = std::is_same_v<C, char> || std::is_same_v<C, char8_t>;
    template <typename T>
    inline constexpr bool IsByteString = false;
    template <ByteChar C, typename Traits, typename Alloc>
    inline constexpr bool IsByteString<std::basic_string<C, Traits, Alloc>> = true;
    template <typename T>
    inline constexpr bool IsByteStringView = false;
    template <ByteChar C, typename Traits>
    inline constexpr bool IsByteStringView<std::basic_string_view<C, Traits>> = true;

    // 쓰기 전용(읽기는 std::string).
    template <typename T>
    concept CharPointer = std::is_same_v<T, const char*> || std::is_same_v<T, char*>;

    template <typename C>
    concept WideChar = std::is_same_v<C, wchar_t> || std::is_same_v<C, char16_t> || std::is_same_v<C, char32_t>;

    // 문자 배열(리터럴·고정 버퍼)은 고정 배열이 아니라 문자열로 쓴다(널 앞까지). 쓰기 전용.
    template <typename T>
    concept CharArray = std::is_bounded_array_v<T> && (ByteChar<std::remove_cv_t<std::remove_extent_t<T>>> ||
                                                       WideChar<std::remove_cv_t<std::remove_extent_t<T>>>);
    template <typename T>
    inline constexpr bool IsWideString = false;
    template <WideChar C, typename Traits, typename Alloc>
    inline constexpr bool IsWideString<std::basic_string<C, Traits, Alloc>> = true;
    template <typename T>
    inline constexpr bool IsWideStringView = false;
    template <WideChar C, typename Traits>
    inline constexpr bool IsWideStringView<std::basic_string_view<C, Traits>> = true;

    template <typename T>
    inline constexpr bool IsOptional = false;
    template <typename T>
    inline constexpr bool IsOptional<std::optional<T>> = true;

    template <typename T>
    inline constexpr bool IsVariant = false;
    template <typename... Ts>
    inline constexpr bool IsVariant<std::variant<Ts...>> = true;

    template <typename T>
    inline constexpr bool IsTupleLike = false; // pair, tuple (std::array는 고정 배열로 따로 다룬다)
    template <typename A, typename B>
    inline constexpr bool IsTupleLike<std::pair<A, B>> = true;
    template <typename... Ts>
    inline constexpr bool IsTupleLike<std::tuple<Ts...>> = true;

    // 크기 0 타입은 컨테이너 원소 금지: 읽기의 개수 검사가 "원소당 최소 1바이트"를 가정해 거짓 개수를 막는다.
    template <typename T>
    inline constexpr bool IsZeroSize = std::is_same_v<T, std::monostate>;
    template <typename... Ts>
    inline constexpr bool IsZeroSize<std::tuple<Ts...>> = (IsZeroSize<Ts> && ...);
    template <typename A, typename B>
    inline constexpr bool IsZeroSize<std::pair<A, B>> = IsZeroSize<A> && IsZeroSize<B>;

    template <typename T>
    inline constexpr bool IsDuration = false;
    template <typename Rep, typename Period>
    inline constexpr bool IsDuration<std::chrono::duration<Rep, Period>> = true;

    template <typename T>
    inline constexpr bool IsTimePoint = false;
    template <typename Clock, typename Duration>
    inline constexpr bool IsTimePoint<std::chrono::time_point<Clock, Duration>> = true;

    template <typename T>
    inline constexpr bool IsStdArray = false;
    template <typename T, std::size_t N>
    inline constexpr bool IsStdArray<std::array<T, N>> = true;

    template <typename T>
    concept FixedArray = IsStdArray<T> || std::is_bounded_array_v<T>;

    template <typename T>
    concept KeyValueContainer = requires {
        typename T::key_type;
        typename T::mapped_type;
    };

    template <typename T>
    concept WritableSequence = std::ranges::sized_range<T>;

    template <typename T>
    concept ReadableSequence = std::ranges::sized_range<T> && requires(T& container) {
        typename T::value_type;
        container.clear();
    };

    // blittable 타입의 배열은 memcpy 한 번으로 쓰고 읽는다(바이트는 필드마다 쓴 것과 같다). bool 은 0/1 검사 때문에 제외,
    // SERIALIZE_FIELDS 클래스는 필드가 모두 blittable·선언 순서대로·크기 합 = sizeof(빈틈 없음)일 때만.
    // 빠른 길을 꼭 타야 하는 타입은 static_assert(Core::Blittable<T>); 를 붙인다(구조가 바뀌면 빌드 에러).
    namespace Detail
    {
        template <typename T>
        consteval bool IsBlittable();
    } // namespace Detail

    template <typename T>
    concept Blittable = Detail::IsBlittable<T>();

    namespace Detail
    {
        template <typename Self, typename... Fields>
        consteval bool IsPackedInOrder(const Self& /*self*/, const Fields&... fields)
        {
            if constexpr (!(Blittable<Fields> && ...) || (sizeof(Fields) + ... + 0) != sizeof(Self))
            {
                return false;
            }
            else
            {
                const std::array<const void*, sizeof...(Fields)> addresses{{static_cast<const void*>(&fields)...}};
                for (auto i = std::size_t{1}; i < addresses.size(); ++i)
                {
                    if (!(addresses[i - 1] < addresses[i]))
                    {
                        return false;
                    }
                }
                return true;
            }
        }

        template <typename T>
        consteval bool IsBlittable()
        {
            if constexpr (Primitive<T>)
            {
                return !std::is_same_v<T, bool>;
            }
            else if constexpr (IsStrongId<T>)
            {
                // 멤버가 감싼 값 하나뿐이라(trivially copyable) 메모리가 곧 그 값의 바이트다.
                return IsBlittable<typename T::ValueType>();
            }
            // 기본 생성한 값을 컴파일 시간에 만들 수 있어야 검사할 수 있다. 못 만들면 그냥 아니라고 본다.
            else if constexpr (std::is_trivially_copyable_v<T> && std::is_default_constructible_v<T> &&
                               requires { typename std::bool_constant<T{}.template IsBlittableLayout<T>()>; })
            {
                return T{}.template IsBlittableLayout<T>();
            }
            else
            {
                return false;
            }
        }
    } // namespace Detail
} // namespace Core

// 적은 순서가 곧 직렬화 순서다(바꾸면 와이어 형식이 바뀐다). 필드 없이 SERIALIZE_FIELDS() 도 된다(0바이트).
// 쓰는 쪽이 ByteWriter.h·ByteReader.h 를 include 한다.
#define SERIALIZE_FIELDS(...)                                                                                          \
    void Write(Core::ByteWriter& writer) const                                                                         \
    {                                                                                                                  \
        writer.WriteFields(__VA_ARGS__);                                                                               \
    }                                                                                                                  \
    void Read(Core::ByteReader& reader)                                                                                \
    {                                                                                                                  \
        reader.ReadFields(__VA_ARGS__);                                                                                \
    }                                                                                                                  \
    /* Core::Blittable 검사용(템플릿이라 검사할 때만 만들어진다) */                                                    \
    template <typename Self>                                                                                           \
    consteval bool IsBlittableLayout() const                                                                           \
    {                                                                                                                  \
        return Core::Detail::IsPackedInOrder(static_cast<const Self&>(*this), __VA_ARGS__);                            \
    }
