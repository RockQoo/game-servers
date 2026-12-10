#pragma once

#include "Server/Core/Src/Base/BasicTypes.h"

namespace Core
{
    class ByteWriter;

    // 불변 규칙: 모델 메모리에 적용한 변경은 반드시 태스크로 남는다 -- 목록이 곧 "실제로 적용된 변경"이어야
    // 역순 롤백이 정확하고 클라이언트가 같은 목록을 적용해 서버와 맞는다. 구현은 Core::PairedTask 하나뿐이다.
    // 바이트가 아니라 객체로 드는 이유: 실패한 요청은 직렬화하지 않고 롤백은 다시 파싱하지 않는다(대가는 태스크마다 힙 할당).
    class ITask
    {
    public:
        using UPtr = std::unique_ptr<ITask>;

        virtual ~ITask() = default;

        ITask(const ITask&) = delete;
        ITask& operator=(const ITask&) = delete;
        ITask(ITask&&) = delete;
        ITask& operator=(ITask&&) = delete;

        [[nodiscard]] virtual uint16_t Kind() const noexcept = 0;

        // 성공으로 끝난 작업 단위만 한 번 부른다.
        virtual void Write(ByteWriter& writer) const = 0;

    protected:
        ITask() = default;
    };
}
