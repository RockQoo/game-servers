#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>

namespace Core
{
    // 생성된 Visit<파일>Packet 의 결과. 로그는 부른 쪽이 정한다(자리마다 문구가 다르다).
    enum class EPacketVisit : uint8_t
    {
        Handled,
        // 그 id 의 패킷인데 풀지 못했다
        Malformed,
        // visitor 가 받지 않는 패킷이거나 그 파일에 없는 id
        NotHandled,
    };

    // 람다 여러 개를 visitor 하나로: Core::Overloaded{[](const A&) {...}, [](const B&) {...}}.
    template <typename... TFunctions>
    struct Overloaded : TFunctions...
    {
        using TFunctions::operator()...;
    };

    // visitor 가 TPacket 을 받지 않으면 풀지 않는다. 받으면 지역 값으로 풀어 lvalue 로 넘긴다(안의 컨테이너를 옮겨 가도 된다).
    // TryFromBytes 는 한정 없이 불러 ADL 로 TPacket 네임스페이스(Common)의 것을 찾는다 -- Core 는 와이어 포맷을 모른다.
    template <typename TPacket, typename TVisitor>
    [[nodiscard]] EPacketVisit VisitPacketAs([[maybe_unused]] const std::span<const std::byte> payloadBytes,
                                             [[maybe_unused]] TVisitor& visitor)
    {
        if constexpr (!std::is_invocable_v<TVisitor&, TPacket&>)
        {
            return EPacketVisit::NotHandled;
        }
        else
        {
            TPacket packet{};
            if (!TryFromBytes(packet, payloadBytes))
            {
                return EPacketVisit::Malformed;
            }
            visitor(packet);
            return EPacketVisit::Handled;
        }
    }
}
