#pragma once

// `--idtest <노드번호> <스레드수> <스레드당개수> [random]`: 다중 스레드에서 id 중복이 없는지, 클러스터 인덱스에
// 순차 삽입되는지 본다(결과는 Src/Server/Sql/verify_unique_keys.sql).
// 프로세스를 여러 개 띄워 쓴다: 생성기가 프로세스당 싱글턴이고, 실제 사고(노드 번호 겹침)는 프로세스 사이에서 난다.
[[nodiscard]] int32_t RunIdTest(const std::string& connectionString, const uint32_t nodeId,
                                 const size_t threadCount, const size_t perThread,
                                 const bool isRandomMode);
