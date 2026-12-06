#pragma once

#include "Server/Core/Src/Base/BasicTypes.h"

namespace Core
{
    class ByteWriter;

    // UnitOfWork에 쌓이는 변경 기록 하나.
    //
    // **본문 모양(New + Prev)은 Core 가 정한다.** 구현은 Core::PairedTask 하나뿐이고(PairedTask.h), 모든 태스크가
    // "적용한 값(New)과 직전 값(Prev)을 같은 타입으로 하나씩" 들고, 바이트로는 그 둘을 이어 쓴다. 값 타입과 종류
    // 번호는 템플릿 인자로 받으므로 Core 는 여전히 게임(우편·재화가 무엇인지)을 모른다. 역연산(롤백)은 뜻을 아는
    // 콘텐츠 계층이 Kind()로 분기해서 한다.
    //
    // **불변 규칙**: 모델 메모리에 적용한 변경은 반드시 여기 태스크로 남아야 한다. 태스크
    // 목록이 곧 "실제로 적용된 변경"이어야 역순 롤백이 정확하고, 클라이언트가 같은 목록을
    // 적용해 서버와 상태가 맞는다.
    //
    // **왜 직렬화된 바이트가 아니라 타입 있는 객체인가**: 기록 시점에 직렬화해두면 (1) 실패로
    // 끝나는 요청도 직렬화 비용을 내고, (2) 롤백할 때 그 바이트를 다시 파싱해야 한다. 객체로
    // 들고 있으면 직렬화는 성공할 때 한 번만 하고(Write), 롤백은 필드를 그대로 쓴다. 대가는 태스크마다
    // 힙 할당이고, 부하 테스트에서 문제가 되면 종류별 오브젝트 풀을 넣을 자리가 여기다.
    //
    // 이름에 I 접두사를 붙인 건 `namespace Task`와 클래스 이름이 겹치기 때문이다
    // (IPacketHandler와 같은 규약).
    class ITask
    {
    public:
        virtual ~ITask() = default;

        ITask(const ITask&) = delete;
        ITask& operator=(const ITask&) = delete;
        ITask(ITask&&) = delete;
        ITask& operator=(ITask&&) = delete;

        // World와 클라이언트가 같은 값으로 분기하는 태스크 종류(Common::ETaskType).
        [[nodiscard]] virtual uint16_t Kind() const noexcept = 0;

        // 본문을 쓴다: New 다음 Prev(같은 타입 두 개). 성공으로 끝난 작업 단위만 한 번 부른다.
        virtual void Write(ByteWriter& writer) const = 0;

    protected:
        ITask() = default;
    };
}
