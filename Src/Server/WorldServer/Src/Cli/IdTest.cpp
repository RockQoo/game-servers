#include "pch.h"
#include "Cli/IdTest.h"

#include "Server/Core/Src/Db/DbConnection.h"

#include "Server/Core/Src/Base/RUID.h"

namespace
{
    // 생성과 삽입을 청크로 번갈아 한다: 몰아서 만들면 타임스탬프가 좁은 구간에 몰려(500만 개가 238ms)
    // 여러 프로세스가 같은 키 구간에 꽂아 단편화가 98%까지 간다. 실제 서버는 만들자마자 쓴다.
    constexpr size_t kChunkPerThread = 1000;

    struct IdTestOptions
    {
        std::string connectionString;
        uint32_t nodeId{};
        size_t threadCount{};
        size_t perThread{};
        bool isRandomMode{};
    };

    struct IdTestTimes
    {
        uint64_t generateUs = 0;
        uint64_t insertUs = 0;
    };

    // 여러 프로세스가 같은 테이블에 넣으므로 COUNT(*)가 아니라 id 의 노드 비트로 이 노드 몫만 센다.
    std::optional<int64_t> CountRowsForNode(const std::string& connectionString, const uint32_t nodeId)
    {
        try
        {
            Core::DbConnection dbConnection(connectionString);
            Core::DbResult resultSets;
            dbConnection.Execute({Core::DbCommand{"dbo.usp_unique_keys_count_by_node",
                                                 {static_cast<int64_t>(nodeId)}}},
                               false, &resultSets);
            const auto* const rowValues = Core::FirstRow(resultSets);
            return rowValues != nullptr ? Core::GetInt64(*rowValues, 0) : std::nullopt;
        }
        catch (const Core::DbException& ex)
        {
            std::cout << "[idtest] 행 수 조회 실패: " << ex.what() << "\n";
            return std::nullopt;
        }
    }

    // 대조군(무작위 키)도 같은 경로로 같은 개수를 만든다: 키 순서만 달라야 단편화를 비교할 수 있다.
    void FillBucket(std::vector<int64_t>& bucketIds, const IdTestOptions& options, const size_t index,
                    const size_t done, const size_t thisChunk)
    {
        // 시드에 nodeId 가 꼭 들어가야 한다: 빠지면 프로세스마다 같은 난수열이 나와 서로 겹친다.
        std::mt19937_64 randomEngine(
            (static_cast<uint64_t>(options.nodeId) << 48) ^ (static_cast<uint64_t>(index) << 32)
            ^ static_cast<uint64_t>(done) ^ 0x9E3779B97F4A7C15ull);
        std::uniform_int_distribution<int64_t> distribution(
            1, std::numeric_limits<int64_t>::max());

        bucketIds.clear();
        bucketIds.reserve(thisChunk);
        for (size_t count = 0; count < thisChunk; ++count)
        {
            bucketIds.push_back(options.isRandomMode
                ? distribution(randomEngine)
                : Core::Ruid::Create());
        }
    }

    void GenerateChunks(const IdTestOptions& options, std::vector<std::vector<int64_t>>& chunks, const size_t done,
                        const size_t thisChunk)
    {
        std::vector<std::thread> workers;
        workers.reserve(options.threadCount);
        for (size_t index = 0; index < options.threadCount; ++index)
        {
            workers.emplace_back([&chunks, &options, index, thisChunk, done]
            {
                FillBucket(chunks[index], options, index, done, thisChunk);
            });
        }

        for (auto& worker : workers)
        {
            worker.join();
        }
    }

    // 정렬해서 넣는다: 버킷을 그냥 이어 붙이면 버킷1의 첫 id 가 버킷0의 끝보다 작아 인덱스 중간에
    // 꽂힌다(단일 노드인데도 단편화 93%). 실제 서버는 도착 순서가 곧 생성 순서다.
    std::vector<int64_t> SortedRoundIds(const std::vector<std::vector<int64_t>>& chunks, const size_t roundSize)
    {
        std::vector<int64_t> roundIds;
        roundIds.reserve(roundSize);
        for (const auto& bucketIds : chunks)
        {
            roundIds.insert(roundIds.end(), bucketIds.begin(), bucketIds.end());
        }
        std::sort(roundIds.begin(), roundIds.end());
        return roundIds;
    }

    void GenerateAndInsertRound(Core::DbConnection& dbConnection, const IdTestOptions& options,
                                std::vector<std::vector<int64_t>>& chunks, const size_t done,
                                std::vector<int64_t>& allIds, IdTestTimes& times)
    {
        const size_t thisChunk = (options.perThread - done < kChunkPerThread) ? options.perThread - done
                                                                              : kChunkPerThread;

        const auto generateStartedAt = std::chrono::steady_clock::now();
        GenerateChunks(options, chunks, done, thisChunk);
        const auto generatedAt = std::chrono::steady_clock::now();
        times.generateUs += static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
            generatedAt - generateStartedAt).count());

        const auto roundIds = SortedRoundIds(chunks, options.threadCount * thisChunk);
        dbConnection.ExecuteMany(options.isRandomMode ? "dbo.usp_unique_keys_random_insert"
                                                      : "dbo.usp_unique_keys_insert",
                                 roundIds);
        allIds.insert(allIds.end(), roundIds.begin(), roundIds.end());

        times.insertUs += static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - generatedAt).count());
    }

    [[nodiscard]] int32_t InsertAll(const IdTestOptions& options, std::vector<int64_t>& allIds, IdTestTimes& times)
    {
        try
        {
            Core::DbConnection dbConnection(options.connectionString);
            std::vector<std::vector<int64_t>> chunks(options.threadCount);

            for (size_t done = 0; done < options.perThread; done += kChunkPerThread)
            {
                GenerateAndInsertRound(dbConnection, options, chunks, done, allIds, times);
            }
        }
        catch (const Core::DbException& ex)
        {
            // 중복 키는 여기로 오지 않는다: SP 가 CATCH 로 RETURN 코드를 주는데 ExecuteMany 는 그 값을 못 읽는다.
            // 그래서 중복은 아래 행 수 대조가 본다.
            std::cout << "[idtest] DB 삽입 실패: " << ex.what()
                      << " (SQLSTATE=" << ex.SqlState() << ")\n";
            return EXIT_FAILURE;
        }
        return EXIT_SUCCESS;
    }

    // 증가분을 본다: 테이블을 비우지 않고 다시 돌리면 이전 행이 남아 있다.
    [[nodiscard]] bool IsRowCountMatched(const std::optional<int64_t> beforeCount,
                                         const std::optional<int64_t> afterCount, const size_t total)
    {
        const auto inserted = (afterCount && beforeCount) ? *afterCount - *beforeCount : -1;
        const bool isMatched = (inserted == static_cast<int64_t>(total));

        std::cout << "[idtest] 행 수 대조 " << inserted << " / " << total
                  << (isMatched ? "  PASS" : "  FAIL(중복이 건너뛰어졌다)") << "\n";
        return isMatched;
    }

    size_t PerSecond(const size_t count, const uint64_t micros)
    {
        return micros > 0 ? count * 1000000 / micros : count;
    }

    // DB PK 가 이미 막지만 여기서 걸리면 같은 프로세스 안에서 겹쳤다는 것이 바로 드러난다.
    [[nodiscard]] bool HasDuplicateAfterReport(std::vector<int64_t>& allIds, const size_t total,
                                               const IdTestTimes& times)
    {
        std::sort(allIds.begin(), allIds.end());
        const bool hasDuplicate = std::adjacent_find(allIds.begin(), allIds.end()) != allIds.end();
        const size_t uniqueCount = static_cast<size_t>(std::unique(allIds.begin(), allIds.end()) - allIds.begin());

        std::cout << "[idtest] 생성 " << times.generateUs / 1000 << "ms (" << PerSecond(total, times.generateUs)
                  << "/초), 고유 " << uniqueCount << " / " << total
                  << (hasDuplicate ? "  메모리 중복검사 FAIL" : "  메모리 중복검사 PASS") << "\n";
        std::cout << "[idtest] DB 삽입 " << times.insertUs / 1000 << "ms ("
                  << PerSecond(total, times.insertUs) << "/초)\n";

        // 시퀀스 소진은 여기서 0이 아닌 게 정상이다(최대 속도 합성 부하라 ms당 4,096개 상한에 닿는다).
        // 시계 역행이 0이 아니면 부하와 무관하니 시스템 시계를 의심한다.
        const auto health = Core::Ruid::GetHealth();
        std::cout << "[idtest] Health 시퀀스소진 " << health.sequenceExhaustedCount
                  << ", 시계역행 " << health.clockRollbackCount
                  << " (최대 " << health.maxRollbackMs << "ms)\n";
        return hasDuplicate;
    }
}

// 여러 프로세스가 같은 DB 테이블에 부으면 노드 번호 겹침이 PK 위반으로 바로 드러난다.
int32_t RunIdTest(const std::string& connectionString, const uint32_t nodeId,
                                const size_t threadCount, const size_t perThread,
                                const bool isRandomMode)
{
    Core::Ruid::Init(nodeId);

    const IdTestOptions options{connectionString, nodeId, threadCount, perThread, isRandomMode};
    const size_t total = threadCount * perThread;
    std::cout << "[idtest] node=" << nodeId << " threads=" << threadCount
              << " perThread=" << perThread << " total=" << total
              << (isRandomMode ? " (대조군: 무작위 키)" : "") << "\n";

    std::vector<int64_t> allIds;
    allIds.reserve(total);
    IdTestTimes times;

    const auto beforeCount = isRandomMode ? std::nullopt : CountRowsForNode(connectionString, nodeId);
    if (const auto exitCode = InsertAll(options, allIds, times); exitCode != EXIT_SUCCESS)
    {
        return exitCode;
    }
    const auto afterCount = isRandomMode ? std::nullopt : CountRowsForNode(connectionString, nodeId);

    // 대조군은 id 에 노드 비트가 없어 건너뛴다(목적은 단편화 비교, 63비트 난수 충돌은 무시할 수준).
    const bool isRowCountMatched = isRandomMode || IsRowCountMatched(beforeCount, afterCount, total);
    const bool hasDuplicate = HasDuplicateAfterReport(allIds, total, times);

    return (hasDuplicate || !isRowCountMatched) ? EXIT_FAILURE : EXIT_SUCCESS;
}
