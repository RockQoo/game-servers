#pragma once

#include "Server/Core/Src/Pipeline/Types.h"

namespace Core
{
    class MessageProcessorBase;

    // 함정: body 의 실제 타입은 핸들러만 안다 -- msgType 하나에 body 구조체 하나가 유일한 규율이고 어긋나면 런타임에 깨진다.
    // 같은 프로세스 안이라 직렬화하지 않고 shared_ptr 로 넘긴다(Session::SPtr 도 그대로 실린다).
    struct Message final
    {
        using UPtr = std::unique_ptr<Message>;

        // 어떤 핸들러를 부를지
        uint32_t msgType{};
        // 어느 프로세서가 처리할지
        ProcessorId targetProcessorId{};
        // 어느 레인으로 갈지
        OwnerId msgOwnerId{};
        // 페이로드 (실제 타입은 핸들러가 안다)
        std::shared_ptr<void> body;

        // 보내는 스레드(PushMsg)가 미리 찾아 둔다 -- 레인 스레드는 조회 없이 호출만 한다.
        MessageProcessorBase* targetProcessor{};
        // LaneSet::Post 가 채운다(큐 대기 시간 측정)
        std::chrono::steady_clock::time_point enqueuedAt{};
    };
}
