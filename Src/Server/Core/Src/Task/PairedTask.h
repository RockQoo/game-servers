#pragma once

#include <concepts>
#include <type_traits>
#include <utility>

#include "Server/Core/Src/Packet/ByteReader.h"
#include "Server/Core/Src/Packet/ByteWriter.h"
#include "Server/Core/Src/Task/ITask.h"
#include "Server/Core/Src/Task/Paired.h"

namespace Core
{
    // 태스크 값이 될 수 있는 타입: SERIALIZE_FIELDS 로 읽고 쓰는 구조체(ByteWritable + ByteReadable). 읽을 때 빈 값부터 채우므로
    // 기본 생성도 된다. 정수 하나·std::string 같은 맨 값은 안 된다 -- 값은 이름 있는 필드로 와이어에 실려야 받는 쪽이 같은 구조체로 읽는다.
    template <typename T>
    concept TaskValue = ByteWritable<T> && ByteReadable<T> && std::default_initializable<T> && std::is_class_v<T>;

    // 태스크 종류 번호: 밑 타입이 uint16_t 인 enum 값(Common::ETaskType). ITask::Kind 와 와이어(TaskRecord::kind)가 uint16 이다.
    template <auto kKind>
    concept TaskKindValue = std::is_enum_v<decltype(kKind)> && std::same_as<std::underlying_type_t<decltype(kKind)>, uint16_t>;

    // **모든 태스크의 단 하나뿐인 모양.** 종류(kKind)와 값 타입(TValue)만 다르고, 들고 있는 것은 같은 타입의 New·Prev 한 쌍이다.
    //
    //   - 만드는 길은 생성자 하나(next, prev). UnitOfWork::AddTask 도 이 둘만 받으므로 "종류 하나 더", "개수만 따로" 같은 곁가지
    //     값을 실을 자리가 없다. 식별자(재화 종류, itemId)도 값 구조체 안에 있고 New·Prev 에 똑같이 들어간다.
    //   - 바이트는 New 다음 Prev(Write). 읽는 쪽은 같은 TValue 두 개로 읽는다(Common::ReadTask) -- 쓰기와 읽기가 같은 타입이라 어긋날 수 없다.
    //   - 없던 쪽(추가의 Prev, 삭제의 New)은 빈 값(생성기가 만든 T::kEmpty)을 넣는다.
    //
    // 컴파일되지 않는 예(강제성):
    //   Core::PairedTask<int64_t, ETaskType::CurrencyUpdate>       // 맨 정수 -- TaskValue 아님
    //   unitOfWork.AddTask<CurrencyUpdateTask>(next, prev, type)   // 세 번째 값을 받을 자리가 없다
    //   unitOfWork.AddTask<MyHandTask>(...)                        // PairedTask 가 아닌 태스크 -- IsPairedTask 아님
    template <TaskValue TValue, auto kKind>
        requires TaskKindValue<kKind>
    class PairedTask final : public ITask
    {
    public:
        using ValueType = TValue;
        static constexpr uint16_t kTaskKind = std::to_underlying(kKind);

        PairedTask(TValue next, TValue prev)
            : _value(std::move(next), std::move(prev))
        {
        }

        [[nodiscard]] uint16_t Kind() const noexcept override { return kTaskKind; }

        void Write(ByteWriter& writer) const override { writer << _value.New() << _value.Prev(); }

        [[nodiscard]] const Paired<TValue>& Value() const noexcept { return _value; }

    private:
        Paired<TValue> _value;
    };

    // PairedTask 인가. UnitOfWork::AddTask 와 Common::ReadTask 가 이것만 받는다.
    template <typename T>
    inline constexpr bool IsPairedTask = false;
    template <TaskValue TValue, auto kKind>
        requires TaskKindValue<kKind>
    inline constexpr bool IsPairedTask<PairedTask<TValue, kKind>> = true;
}
