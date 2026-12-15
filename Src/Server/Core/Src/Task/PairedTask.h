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
    // 맨 값(정수·string)은 안 된다: 이름 있는 필드로 와이어에 실려야 받는 쪽이 같은 구조체로 읽는다.
    template <typename T>
    concept TaskValue = ByteWritable<T> && ByteReadable<T> && std::default_initializable<T> && std::is_class_v<T>;

    // ITask::Kind 와 와이어(TaskRecord::kind)가 uint16 이다.
    template <auto kKind>
    concept TaskKindValue = std::is_enum_v<decltype(kKind)>
        && std::same_as<std::underlying_type_t<decltype(kKind)>, uint16_t>;

    // 모든 태스크의 단 하나뿐인 모양. 곁가지 값(종류·개수 따로)을 실을 자리를 일부러 두지 않는다 -- 식별자도 값 구조체 안에 넣는다.
    // 읽는 쪽(Common::ReadTask)도 같은 TValue 두 개라 쓰기·읽기가 어긋날 수 없다. 없던 쪽은 T::kEmpty.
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

    template <typename T>
    inline constexpr bool IsPairedTask = false;
    template <TaskValue TValue, auto kKind>
        requires TaskKindValue<kKind>
    inline constexpr bool IsPairedTask<PairedTask<TValue, kKind>> = true;
}
