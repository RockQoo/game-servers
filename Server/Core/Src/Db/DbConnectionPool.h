#pragma once

#include "Server/Core/Src/Db/DbConnection.h"

namespace Core
{
    // DB 레인 스레드마다 커넥션 하나씩을 쥐여주는 곳.
    //
    // **왜 thread_local인가**: DB 큐 그룹은 ownerId 어피니티로 스레드를 고정하므로, "이 작업이
    // 어느 스레드에서 도는가"가 곧 "어느 커넥션을 쓰는가"다. 그래서 빌리고 반납하는 풀 대신
    // 스레드에 커넥션을 붙여두면 되고, 작업마다 빌리고 돌려주는 락이 없다.
    //
    // **소유는 스레드가 아니라 이 풀이다.** thread_local 에는 포인터만 둔다. 커넥션을 thread_local
    // 객체로 두면 레인 스레드가 끝날 때 그 소멸자가 ODBC 연결을 닫는데, Windows 는 thread_local 소멸자를
    // 스레드 종료 과정(로더 락 안)에서 부른다. 그 안에서 SQLDisconnect 가 드라이버 쪽 정리를 기다리면
    // 교착되어 레인 join 이 끝나지 않았다(로그인으로 커넥션을 연 뒤 Ctrl+C 하면 서버가 멈춤).
    // 그래서 연결은 레인이 모두 끝난 뒤 이 풀의 소멸자가 메인 스레드에서 닫는다.
    //
    // **풀이 여러 개여도 섞이지 않는다.** 스레드 쪽에는 "어느 풀의 커넥션인가"까지 붙여 두므로,
    // 같은 스레드가 다른 풀을 부르면 그 풀의 커넥션을 새로 받는다(테스트가 풀을 여러 번 만든다).
    // 스레드 쪽 캐시는 한 칸이라, 한 스레드가 두 풀을 번갈아 부르면 부를 때마다 새로 만든다 --
    // 서버는 풀 하나를 App 이 소유하므로 그런 호출이 없다.
    class DbConnectionPool
    {
    public:
        explicit DbConnectionPool(std::string connectionString);

        DbConnectionPool(const DbConnectionPool&) = delete;
        DbConnectionPool& operator=(const DbConnectionPool&) = delete;

        // 이 스레드 전용 커넥션. 처음 호출될 때 만들어지고, 이후로는 같은 것을 돌려준다.
        // 실제 연결은 첫 Execute에서 일어난다(생성 시점에 DB가 안 떠 있어도 기동은 되게).
        [[nodiscard]] DbConnection& ForCurrentThread();

        // 지금까지 만들어진 커넥션 수 = 이 풀을 부른 스레드 수.
        [[nodiscard]] size_t Size() const;

    private:
        const std::string _connectionString;

        // 풀마다 다른 값. 스레드 쪽 캐시가 "내 풀의 커넥션인가"를 가리는 데 쓴다 -- 주소로 가리면
        // 풀이 소멸한 뒤 같은 주소에 새 풀이 생겼을 때 죽은 커넥션을 돌려준다.
        const uint64_t _generation;

        // 레인 스레드 수만큼만 생긴다. 잠금은 스레드마다 처음 한 번(커넥션을 만들 때)만 잡는다.
        mutable std::mutex _mutex;
        std::vector<std::unique_ptr<DbConnection>> _connections;
    };
}
