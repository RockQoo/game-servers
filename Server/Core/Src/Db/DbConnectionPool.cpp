#include "pch.h"

#include "Server/Core/Src/Db/DbConnectionPool.h"

namespace
{
    // 풀마다 다른 번호. 0은 "아직 어느 풀의 커넥션도 아니다"로 쓴다.
    std::atomic<uint64_t> s_nextGeneration{1};

    // 이 스레드가 마지막으로 받은 커넥션과 그 커넥션을 준 풀의 번호.
    struct ThreadConnection
    {
        uint64_t generation{};
        Core::DbConnection* connection{};
    };
}

namespace Core
{
    DbConnectionPool::DbConnectionPool(std::string connectionString)
        : _connectionString(std::move(connectionString))
        , _generation(s_nextGeneration.fetch_add(1, std::memory_order_relaxed))
    {
    }

    DbConnection& DbConnectionPool::ForCurrentThread()
    {
        // 포인터만 스레드에 붙인다. 커넥션은 _connections 가 소유하고, 풀이 소멸할 때(레인 join 뒤,
        // 메인 스레드) 닫힌다 -- 이유는 헤더의 클래스 주석.
        thread_local ThreadConnection t_connection;
        if (t_connection.generation != _generation)
        {
            auto created = std::make_unique<DbConnection>(_connectionString);
            t_connection = {_generation, created.get()};
            const std::lock_guard lock(_mutex);
            _connections.push_back(std::move(created));
        }
        return *t_connection.connection;
    }

    size_t DbConnectionPool::Size() const
    {
        const std::lock_guard lock(_mutex);
        return _connections.size();
    }
}
