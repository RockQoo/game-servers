#include "Server/Common/Src/PacketId.h"

// Common 은 헤더 전용이라 이 파일이 없으면 .lib 에 심볼이 없어 링커가 LNK4221 을 낸다(빌드 앵커).
// Common 은 pch 를 안 써서 이 TU 가 PacketId.h 가 혼자 컴파일되는지 보는 자리이기도 하다.
// 여기에 로직을 넣지 말 것: 함수가 필요하면 그 계약의 헤더 옆에 .cpp 를 만든다.
namespace Common
{
    namespace
    {
        [[maybe_unused]] constexpr auto kBuildAnchor = PacketId::C2ZEcho;
    }
}
