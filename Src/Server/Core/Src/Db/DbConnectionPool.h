#pragma once

#include "Server/Core/Src/Db/DbConnection.h"

namespace Core
{
    // DB 레인 스레드마다 커넥션 하나(어피니티로 스레드 = 커넥션이라 빌리고 반납하는 잠금이 없다).
    // 소유는 이 풀이고 thread_local 에는 포인터만 둔다: thread_local 객체면 스레드 종료(로더 락 안)에서
    // SQLDisconnect 가 교착해 레인 join 이 끝나지 않는다. 연결은 레인이 끝난 뒤 풀 소멸자가 닫는다.
    // 스레드 캐시는 한 칸이라 한 스레드가 두 풀을 번갈아 부르면 매번 새로 만든다(서버는 풀 하나).
    class DbConnectionPool
    {
    public:
        explicit DbConnectionPool(std::string connectionString);

        DbConnectionPool(const DbConnectionPool&) = delete;
        DbConnectionPool& operator=(const DbConnectionPool&) = delete;

        // 실제 연결은 첫 Execute 에서 한다(DB 가 안 떠 있어도 기동은 되게).
        [[nodiscard]] DbConnection& ForCurrentThread();

        [[nodiscard]] size_t Size() const;

    private:
        const std::string _connectionString;

        // 주소가 아니라 번호로 풀을 가린다: 소멸한 풀 주소에 새 풀이 생기면 죽은 커넥션을 돌려준다.
        const uint64_t _generation;

        mutable std::mutex _mutex;
        std::vector<std::unique_ptr<DbConnection>> _connections;
    };
}
