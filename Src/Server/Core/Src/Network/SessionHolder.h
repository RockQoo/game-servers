#pragma once

#include "Server/Core/Src/Network/Session.h"

namespace Core
{
    // 나가는 연결 하나를 든다. 어느 스레드에서든 부를 수 있다: 세우고 끊는 것은 I/O 스레드, 읽는 것은 레인·타이머라
    // 포인터 바꾸기와 읽기가 겹친다.
    // Get 이 값으로 주는 이유: 참조면 락 밖에서 들고 있다가 Clear() 뒤 댕글링이 된다.
    class SessionHolder
    {
    public:
        using UPtr = std::unique_ptr<SessionHolder>;

        void Set(const Session::SPtr& session)
        {
            std::unique_lock lock(_mutex);
            _session = session;
        }

        void Clear()
        {
            std::unique_lock lock(_mutex);
            _session.reset();
        }

        [[nodiscard]] Session::SPtr Get() const
        {
            std::shared_lock lock(_mutex);
            return _session;
        }

    private:
        mutable std::shared_mutex _mutex;
        Session::SPtr _session;
    };
}
