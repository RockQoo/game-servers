# game-servers

C++23과 Windows IOCP로 만든 **분산 게임 서버**입니다. 서버에는 외부 라이브러리가 없습니다(표준 C++ + Windows API, 테스트만 gtest).

MMORPG 서버를 프로세스 세 종류(Gateway / World / Zone)로 단순화하고, 한 가지 질문에 집중했습니다.

> **게임 상태를 락 없이, 그러면서도 멀티스레드로 처리하려면 어떻게 나눠야 하는가?**

답은 "락을 없앤다"가 아니라 **"락이 필요한 자리를 세어서 줄인다"** 입니다. 데이터마다 누가 만지는지를 따져
세 가지 방법 중 하나를 골랐습니다.

| 방법 | 쓰는 자리 | 예 |
|---|---|---|
| ① 레인 어피니티 | 주인이 분명한 데이터 | 플레이어의 지갑·가방, 세션의 소켓 상태 |
| ② 스냅샷 전달 | 다른 레인이 읽어야 하는 것 | 틱이 도는 유닛 목록, 옆 존에 보내는 고스트 |
| ③ 명시적 락(`RwLocked`) | 주인을 가로질러 읽는 자리 | 유닛 컴포넌트(이동·전투), World의 접속자 표 |

| | |
|---|---|
| **언어 / 빌드** | C++23(`/std:c++23preview`), MSVC v145, x64 전용, `.vcxproj` |
| **규모** | C++ 소스 276개(생성 코드 포함) + 테스트 54개. 정적 라이브러리 2(Core, Common) + 서버 실행 파일 3 + 테스트 실행 파일 13 |
| **외부 의존성** | 서버 없음. 네트워크는 IOCP 직접 구현, DB는 SQL Server(ODBC). 테스트만 gtest(vcpkg) |
| **함께 넣은 것** | DB 스키마·저장 프로시저(`Src/Server/Sql/`), 서버 확인용 Godot 클라이언트(`Src/Client/`), 부하 봇(`Tools/StressBot/`), 서버·클라이언트 공용 정의 코드 생성기(`Shared/Schema/` → `Tools/CodeGen/`), 문제 해결 기록(`Docs/`) |

## 이 프로젝트에서 보여 드리고 싶은 것

| 역량 | 어디서 볼 수 있나 |
|---|---|
| **락을 줄이는 동시성 설계** | 메시지마다 주인(`ownerId`)을 정해 같은 주인은 같은 스레드에서만 처리합니다. 네트워크도 같은 원칙으로 세션을 I/O 스레드 하나에 묶었습니다 → [핵심 기술 1·2·3](#핵심-기술) |
| **IOCP 네트워크 직접 구현** | 워커마다 완료 포트 하나, AcceptEx/ConnectEx, 송신 묶기, 수명 관리 → [3. 네트워크](#3-네트워크-io-스레드마다-완료-포트-하나) |
| **프로세스를 넘는 순서 보장** | 스레드 하나 안의 순서만으로는 부족한 순간(존 이동, 로그인 직후 종료, 요청 직후 종료)을 찾아 하나씩 막았습니다 → [6. 떠나는 순간의 순서](#6-떠나는-순간의-순서를-지킨다--콘텐츠-잠금과-두-단계-퇴장) |
| **메모리 우선 + 트랜잭션 일관성** | 메모리에서 먼저 확정하고 응답한 뒤, 변경 묶음 하나를 DB 트랜잭션 하나로 씁니다. 실패하면 역순으로 되돌립니다 → [4·5](#4-변경은-unitofwork로-기록하고-실패하면-역순으로-되돌린다) |
| **심리스 월드** | 시야를 Near/Far 두 단계로 나눠 넓게 보면서 받는 사람을 줄이고, 존 경계 너머를 고스트로 복제해 보여 줍니다 → [7·8](#7-시야aoi-near와-far) |
| **부하에서 병목 찾기** | 봇 500명에서 생긴 멈춤을 덤프로 진단해 송신 구조와 이동 통지를 고쳤습니다 → [성능과 문제 해결 기록](#성능과-문제-해결-기록-docs) |

---

## 전체 구조

```
Client ──▶ GatewayServer ──▶ WorldServer ──▶ ZoneServer
           (중계만 함)        (로그인·라우팅·DB)   (게임 로직)
                                  │
                                  ▼
                              SQL Server
```

| 프로세스 | 하는 일 | 스레드 (기본 설정) |
|---|---|---|
| **Gateway** | 클라이언트 접속을 받아 World로 중계. 게임 로직 없음. 클라이언트가 보낼 수 없는 패킷 id를 받으면 바로 끊고 경고 로그. 접속 뒤 5초 안에 첫 패킷이 없거나 World가 지시하면 소켓을 닫음 | I/O 2 |
| **World** | 로그인, "누가 어느 존·채널에 있나" 관리, 존 이동 결정, 고스트 중계, DB 관문, 무패킷 시간 초과(13초, 로그인 전 포함) 판단 | I/O 2 · Basic 8 · Db 4 · Timer 1 |
| **Zone** | 존과 플레이어의 권위 상태(이동, 전투, 몬스터, 룻, 우편, 재화, 가방, 레벨) | I/O 2 · LB 2 · Basic 8 · Tick(존마다 1) · UnitTick 4(Tick 과 같이 유닛 병렬 틱) · Broadcast 4 · Timer 1 |

Zone은 두 프로세스로 띄워 맵을 2×2 존(한 변 200)으로 나눕니다.

```
 y:[200,400)   존 1   존 2      ← ZoneServer.exe 1,2
 y:[0,200)     존 3   존 4      ← ZoneServer.exe 3,4
               x:[0,200)  x:[200,400)
```

존 경계를 넘는 이동은 **재접속 없이** 넘어갑니다. Zone이 경계를 넘었다고 World에 알리면, World가 좌표로 새 존을 찾아
그 존으로 플레이어 상태를 보내고, 떠난 존에는 퇴장을 알립니다. 같은 프로세스 안의 이동(1↔2)도 지름길 없이 같은 경로를
탑니다. 세로 이동(1↔3)은 프로세스(TCP 링크)를 넘습니다.

---

## Core에 있는 것

`Src/Server/Core`는 **게임을 모르는** 정적 라이브러리입니다(서버 종류·존·플레이어라는 말이 나오지 않습니다).
모듈은 폴더로만 나누고 namespace는 `Core` 하나입니다. 모듈마다 gtest 실행 파일이 하나씩 있습니다(Thread 는 PipelineTests 안).

| 모듈 | 들어 있는 것 | 테스트 |
|---|---|---|
| `Network` | IOCP 서버·클라이언트. `IoWorker`(완료 포트 + 스레드), `Session`(수신·송신 묶기·닫힘), `Listener`(AcceptEx), `Connector`(ConnectEx, 재시도), `SessionManager` | 16 |
| `Pipeline` | 레인. `LaneSet`(스레드 하나 + 큐 하나를 N개), `ownerId` → 레인 배정(`LaneIndexOf`), `MessageProcessor`/`MessageProducer` | 12 |
| `Thread` | `WorkerPool`: 고정 크기 fork-join 풀(부른 스레드도 같이 돎). Zone 유닛 병렬 틱 | 7 |
| `Packet` | `PacketHeader`·`PacketFramer`(스트림 자르기), `ByteWriter`/`ByteReader` + `SERIALIZE_FIELDS`(필드만 적으면 읽고 쓰기), `PacketDispatcher`(id → 핸들러, 문맥 구조체 전달) | 58 |
| `Task` | `UnitOfWork`(변경 Task 기록, 실패 시 역순 되돌리기), `ITask`, `PairedTask`(모든 Task 본문 = 값 구조체 New + Prev) | 8 |
| `Db` | ODBC `DbConnectionPool`(풀이 커넥션 소유), `DbCommand`(저장 프로시저 호출·결과 집합), `DbException`(재시도 판단), `AutoSpCommands`(SP를 모았다가 스코프 끝에 DB 레인으로 한 번에 넘김) | 18 |
| `Sync` | `RwLocked<T>`: 값과 `shared_mutex`를 묶어 잠그지 않고는 못 만지게 하는 래퍼 | 15 |
| `Base` | `RUID`(서버가 정하는 전역 유일 id), `StrongId`, 설정 파일, CSV 읽기(`CsvFile`), UTF-8 검사, 크래시 덤프 | 32 |
| `Timer` | 고해상도 대기 타이머(`CREATE_WAITABLE_TIMER_HIGH_RESOLUTION`) 기반 반복 타이머 | 9 |
| `Log` | 비동기 로거(카테고리·레벨, 키-값 필드) | 6 |
| `Metrics` | 지연 히스토그램(p50·p99), 구간 타이머 | 9 |
| `Console` | Ctrl+C 종료 신호 | - |

`Src/Server/Common`은 서버 둘 이상이 함께 쓰는 계약입니다: 패킷 정의, id 타입, 에러 코드, 콘텐츠 상한, 전투 수치, 노드 번호.
서버끼리는 서로 include하지 않습니다.

---

## 핵심 기술

### 1. 모든 일은 주인(`ownerId`)을 갖는다

메시지마다 주인이 있고, **같은 주인의 메시지는 항상 같은 레인**(스레드 하나 + 큐 하나)으로 갑니다(`hash(ownerId) % laneCount`).
그래서 한 사람의 패킷은 겹치지 않고 보낸 순서대로 처리되고, 그 사람의 상태에는 락이 필요 없습니다.

- 사람에 묶인 일: 로그인 전에는 클라이언트 세션 id, 로그인 뒤에는 `playerId`. World든 Zone이든 같은 값을 씁니다.
- 사람이 아닌 일: 존 틱·브로드캐스트는 존 번호, 서버 간 링크는 링크 세션 id가 주인입니다. 주인이 없는 일은 만들지 않습니다.
- 서버 사이 패킷은 링크마다 봉투 하나(`G2WRelay`, `W2ZPlayerStream`, `Z2WPlayerStream`)에 실려, 받는 쪽은 봉투 맨 앞만 읽고 레인을 고릅니다.

### 2. 존은 레인 다섯 개로 나눈다

`LB`(수신 분배) → `BASIC`(패킷 처리) → `TICK`(존 틱 50ms) → `BROADCAST`(주변 통지) → `TIMER`.
요청, 확정, 발송이 서로 다른 레인에서 일어나므로 느린 발송이 패킷 처리를 막지 않습니다.

- BASIC은 요청을 검사(`MoveValidator`)하고 기록하며, TICK이 위치를 확정합니다. 이동 통지는 입력마다가 아니라 **틱 끝에 받는 사람마다 한 통**으로 모아 나갑니다.
- 유닛 틱은 고정 크기 워커 풀(`Core::WorkerPool`, `zone.cfg` `pools.unit_tick_threads` 기본 4, TICK 레인도 같이 돎)로 병렬로 돕니다(`std::execution::par`에서 바꾼 이유와 측정은 [Docs/thread-tuning.html](Docs/thread-tuning.html)). 유닛은 **컴포넌트**(`MoveComponent`, `CombatComponent`, `MonsterAiComponent`)를 고정 칸 배열로 갖고, 칸마다 `RwLocked` 하나라 유닛 전체 잠금이 없습니다.
- 플레이어 콘텐츠(우편함·지갑·가방·레벨)도 같은 모양의 **모델 칸**(`EPlayerModel`)에 둡니다. 여러 레인이 만지는 모델(우편함: BASIC 요청 + TICK 만료)만 `RwLocked`로 담고, 나머지는 그 사람 BASIC 레인 전용이라 잠금이 없습니다. 콘텐츠마다 파일 하나(`PlayerMail`·`PlayerBag` 등)가 패킷 등록·입장·틱·되돌리기를 갖고, 부르는 곳은 `PlayerContents.cpp` 하나입니다.
- 전투는 두 단계입니다. 1단계 `Request`(공격자의 레인)가 생존·대상·사거리·쿨다운을 보고 큐에 넣고, 2단계 `Resolve`(존 틱, 한 스레드)가 HP를 깎습니다. 플레이어와 몬스터가 같은 길을 씁니다.

### 3. 네트워크: I/O 스레드마다 완료 포트 하나

IOCP 위에 직접 만들었습니다(`Src/Server/Core/Src/Network`). 레인과 같은 원칙을 소켓에도 적용한 것이 요점입니다.

| 결정 | 이유 |
|---|---|
| **워커(`IoWorker`)마다 완료 포트 하나 + 스레드 하나** | 세션은 생성될 때 워커 하나에 라운드로빈으로 묶이고, 그 세션의 수신·송신 완료는 늘 그 스레드에서만 돕니다. 그래서 세션의 버퍼·닫힘 상태에 락이 없습니다 |
| **송신은 "적재는 누구나, 송신은 워커"** | 어느 스레드든 `SendPacket`은 잠금 안에서 프레임을 버퍼에 이어 붙이기만 합니다. 워커는 쌓인 것 전부를 `WSASend` 한 번에 보내고, 그 완료에서 그사이 쌓인 것을 또 한 번에 보냅니다. 처음엔 프레임마다 `PostQueuedCompletionStatus` + `WSASend`였는데, 봇 500명에서 송신 큐가 1,300만 프레임까지 쌓여 바꿨습니다([Docs](Docs/send-batching.html)) |
| **작업 객체(`IoOperation`)가 `OVERLAPPED`를 상속** | 완료가 오면 `OVERLAPPED*`를 그대로 작업으로 바꿔 `Complete`를 부릅니다. 걸려 있는 동안은 작업이 세션의 `shared_ptr`를 쥐어, 마지막 완료가 돌아오기 전에 세션이 해제되지 않습니다 |
| **AcceptEx·ConnectEx** | 리스너마다 AcceptEx 하나를 걸어 두고, 완료되면 `SO_UPDATE_ACCEPT_CONTEXT` 후 다음 것을 겁니다. 서버 간 링크는 ConnectEx(먼저 bind)로 붙고 실패하면 2초 뒤 다시 시도합니다 |
| **타이머: 고해상도 대기 타이머** | 처음엔 스레드풀 타이머를 썼는데 해상도가 15.6ms라 존 틱이 계속 밀렸습니다("타이머가 밀림" 경고 181회). 고해상도 대기 타이머로 바꿔 0회가 됐습니다 |

**버린 대안**: 완료 포트 하나를 모든 스레드가 공유하는 방식이 더 흔합니다. 바쁜 스레드를 피해 완료가 자동으로 나뉘지만,
같은 세션의 완료가 여러 스레드에서 돌 수 있어 세션마다 락(또는 직렬화 장치)이 필요합니다. "주인을 정해 락을 없앤다"가 원칙이라
어피니티를 택했고, 대가로 한 워커에 바쁜 세션이 몰리면 다른 워커가 나눠 받지 못합니다.

### 4. 변경은 UnitOfWork로 기록하고, 실패하면 역순으로 되돌린다

모델(우편함, 지갑, 가방, 레벨)의 메모리를 바꾸면 그 변경을 반드시 UnitOfWork에 Task로 남깁니다. **UnitOfWork 하나 = DB 트랜잭션 하나**입니다.
Task 본문은 모든 종류가 같은 모양으로, 값 구조체의 새 값과 이전 값 한 쌍입니다(`PairedTask`, 종류마다 값 구조체는 `Shared/Schema/task.yml`에서 정함).
우편 구매처럼 모델 두 개에 걸친 변경이 중간에 실패하면 남긴 Task를 역순으로 되돌립니다. 커밋을 깜빡할 수 없게 소멸자가 처리합니다.
Zone은 DB를 모르고, Task 묶음을 World로 올리면 World의 DB 레인이 저장 프로시저 호출을 트랜잭션 하나로 실행합니다.

### 5. id는 DB가 아니라 서버가 정한다 (`RUID`)

메모리에서 먼저 확정하고 응답한 뒤 DB에 쓰는 구조라, DB의 `IDENTITY`로는 응답에 담을 id가 없습니다.
`[시각 41비트][노드 10비트][시퀀스 12비트]`로 전역 유일하고 시간순으로 늘어납니다. 클러스터 인덱스 단편화를 실제로 측정했습니다(단일 노드 0.43%).

### 6. 떠나는 순간의 순서를 지킨다 — 콘텐츠 잠금과 두 단계 퇴장

레인이 지키는 것은 **같은 레인에 들어온 뒤의 순서**뿐입니다. 서로 다른 TCP 링크나 다른 레인에서 나가는 일 사이의 순서는 따로 맞춰야 합니다.

| 순간 | 막지 않으면 | 어떻게 막았나 |
|---|---|---|
| 존 이동을 요청한 뒤 | 떠나는 존이 그 사이 처리한 우편 변경이 World의 스냅샷보다 늦게 도착해, 도착한 존은 그 변경을 모른 채 시작 | 유닛마다 **콘텐츠 잠금**(`shared_mutex`). 변경(UnitOfWork)은 열 때부터 전송을 마칠 때까지 공유로 쥐고, 이동 요청은 독점으로 쥔 채 보냅니다. 요청 뒤에 도착한 요청은 World로 되돌려 보내 새 존에서 처리합니다 |
| 로그인 확정 직후 접속 종료 | 확정 순간 주인이 세션 id에서 playerId로 바뀌어, 옛 레인의 접속 종료와 새 레인의 존 배정이 동시에 돌면 존에 유령이 남음 | PlayerInfo의 작은 잠금으로 "존 입장 전송"과 "퇴장 판단·전송"을 한 줄로 세웁니다 |
| 요청 직후 접속 종료 | 종료는 Gateway 링크로, 마지막 변경은 Zone 링크로 와서 종료가 먼저 처리되면 그 변경이 DB에 남지 않음 | **두 단계 퇴장.** World는 존에 퇴장만 지시하고, 존이 변경을 다 보낸 뒤 보내는 `Z2WLeaveZoneDone`을 받고서 캐시를 지웁니다 |

코드: [Unit.h](Src/Server/ZoneServer/Src/Unit/Unit.h)(`LockContentShared`), [TickProcessor.cpp](Src/Server/ZoneServer/Src/Processor/TickProcessor.cpp)(`RequestZoneTransfer`),
[ZoneProcessor.cpp](Src/Server/ZoneServer/Src/Processor/ZoneProcessor.cpp)(`HandleLeaveZone`), [BasicProcessor.cpp](Src/Server/WorldServer/Src/Processor/BasicProcessor.cpp)(`HandleClientDisconnected`, `HandleLeaveZoneDone`).

### 7. 시야(AOI): Near와 Far

존을 25×25 칸으로 나눈 격자(`AoiGrid`)로 받는 사람을 정합니다. 시야는 5x5 칸이고 두 단계입니다.

- **Near**(3x3): 이동을 틱마다, 공격·피격까지 받습니다.
- **Far**(5x5 테두리): 이동을 4틱(200ms)에 한 번 그 사이 마지막 위치만, 전투는 죽음·부활만 받습니다. Far에서 Near로 들어오면 출현 통지를 다시 보내 묵은 상태를 맞춥니다.

5x5를 모두 틱마다 보내는 것보다 받는 사람이 x0.57입니다(200명 고른 분포, 60.6 → 34.4명). 격자를 쓰는 곳은 존 틱 끝(`Zone::UpdateAoi`) 하나입니다.

### 8. 존 경계 너머 보이기 — 고스트

![존 1과 존 2 경계에 선 모습](Docs/img/zone-boundary.png)

*존 1(왼쪽)에 선 내 캐릭터 화면입니다. 하늘색 세로선이 존 경계이고, 오른쪽은 다른 존(같은 ZoneServer 프로세스의 존 2)입니다.
이름 앞에 `[존 2]`가 붙은 플레이어·몬스터가 고스트입니다. 바닥 색칸은 F3 시야 격자(가운데 내 칸, 노랑 Near 3x3, 파랑 Far 5x5)입니다.
경계 양쪽의 `테스트 몹`은 경계 너머 타격을 확인하려고 세운 죽지 않는 몬스터입니다.*

존마다 따로 돌아 경계 바로 옆에서도 옆 존이 보이지 않던 것을 고쳤습니다. 경계에서 50(시야 반경) 안의 유닛을 틱마다
상태 그대로 묶어 **World를 거쳐** 옆 존에 보내고, 받는 존은 `GhostUnit`으로 자기 격자에 넣습니다. 그러면 7의 통지가 그대로 흘러
클라이언트는 따로 할 일이 없습니다. 존을 건너는 순간에는 고스트를 진짜 유닛으로 바꿔 끼워(`AoiGrid::Replace`) 깜빡임이 없습니다.
한 PC에서 지연은 평균 0.11ms, p99 0.3~0.4ms입니다.
고스트도 때릴 수 있습니다. 타격은 HP를 깎지 않고 다음 고스트 묶음에 실려 원래 존으로 가고, 판정과 HP는 원래 존이 정합니다(`PendingHit::ERoute::Outgoing`).

### 9. 채널

특정 존에 사람이 몰릴 때 나누려는 것입니다. Zone 프로세스 하나 = 채널 하나이고, World의 `ZoneRegistry`가 존·채널별 인원을 들고
입장은 1채널 우선, 존 이동은 지금 채널 우선, 정원을 넘으면 가장 한산한 채널을 고릅니다. 클라이언트는 채널을 모릅니다.

---

## 기능

| 기능 | 흐름 | 패킷 |
|---|---|---|
| 로그인 · 자동 가입 | World가 DB에서 계정을 찾고, 없으면 직업(기사·마법사)을 고르게 한 뒤 만들고, 우편·재화·가방·레벨을 읽어 캐시하고 존에 입장시킵니다. 비밀번호는 PBKDF2 해시 | `C2WLogin` → `W2CLogin`, `W2ZEnterZone` |
| 이동 | BASIC이 검사(`MoveValidator`: 죽음·NaN·월드 밖·한 번 거리 100·이동 예산 = 직업 속도 × 1.2 × 경과 시간, 1초치 상한)하고 기록, 존 틱(50ms)이 위치 확정·경계 판정 후 시야 안 사람에게 한 통씩. 거절이면 서버 위치는 그대로 두고 그 사람에게만 받아들인 마지막 요청 좌표를 보내 되돌립니다. 보정을 보낸 뒤에는 보정 좌표 그대로의 이동(거리 0, 부동소수 오차만 허용)이 와야 기다림이 끝나고, 그 전에 날아오던 예측 위치의 이동은 보정 좌표 바로 옆·예산 안이어도 조용히 버립니다(버린 수 Dropped). 클라이언트·봇은 보정을 받자마자 보정 좌표를 그대로 한 번 보내므로(송신 간격도 거기서 다시 맞춤) 기다림은 RTT 뒤 그 이동으로 끝납니다. 되보내지 않는 클라이언트나 1초가 지나도 돌아오지 않으면 보정을 한 번 더 보내 맞추므로, RTT가 1초 안이면 한 사건에 보정·누적이 한 번입니다(경고 로그는 사람마다 초당 한 줄, 접속 후 누적과 이 존에서 버린 수 포함 -- 버린 수는 존마다 따로, 퇴장 때 그 존에서 생긴 거절·버린 수가 있으면 Info 한 줄, 끊지 않음) | `C2ZMove` → `Z2CMoveNotify`(목록), 거절 `Z2CMoveCorrect` |
| 존 이동(핸드오프) | 경계를 넘으면 존 → World → 새 존. 클라이언트는 새 zoneId만 통지받습니다 | `Z2WZoneTransfer` → `W2ZEnterZone` + `W2ZLeaveZone` |
| 경계 너머 보이기 | 경계 띠 안의 유닛을 World 경유로 옆 존에 복제 | `Z2WGhostSync` → `W2ZGhostSync` |
| 전투 · 몬스터 | 직업마다 기술 1~4개(한 대상·원·부채꼴·직선, 시전·투사체, 키 4 반사 처치 = 켜진 동안 때린 몬스터가 죽음), 경계 너머 고스트도 때림. 몬스터 9종(행동 트리, 보스 광역)이 쫓고 때림. 죽으면 3초 뒤 사라지고 5초 뒤 새로 생김. 처치 경험치로 레벨 업 | `C2ZAttack` → `Z2CAttackNotify`, `Z2CSkillNotify`, `Z2CRespawnNotify`, `Z2CLevelUpNotify` |
| 룻 · 가방 | 몬스터가 골드와 아이템을 떨어뜨리고, 주우면 지갑·가방에 넣고 DB에 저장. 한 명만 줍게 룻 칸 잠금으로 판정. 처치하면 줍지 않아도 처치자에게 바로 넣음(줍기와 같은 길, `loot.kill_grant`) | `C2ZPickup` → `Z2CTaskResult` |
| 우편 추가 · 삭제 · 만료 | 존이 메모리를 바꾸고 UnitOfWork로 World에 올리면, World가 캐시에 반영하고 DB에 씁니다 | `C2ZMailAdd`, `C2ZMailDel` → `Z2CTaskResult` |
| 우편 구매(재화 차감) | 우편 지급과 골드 차감이 한 트랜잭션. 잔액이 모자라면 먼저 넣은 우편을 역순으로 되돌립니다 | `C2ZMailBuy` |
| 채팅 | 같은 존 전원 | `C2ZChat` → `Z2CChatNotify` |
| 접속 유지(KeepAlive) | 클라이언트가 로비 3초·존 안 5초마다 ping. 13초 동안 패킷이 없으면(로그인 전 연결도, 로그인 DB 왕복 중만 빼고) World가 판단해 Gateway에 끊기를 지시하고, Gateway는 소켓만 닫아 평소 퇴장 길을 탑니다. Gateway가 직접 보는 것은 접속 뒤 첫 패킷 5초뿐입니다. 시간 초과 설정은 클라이언트 ping 주기에서 셈한 최소(로그인 대기 4초, 무패킷 11초) 밑이면 기동을 멈춥니다. 소켓에는 TCP keepalive(60초 뒤 5초 간격, 탐침은 Windows 기본 10회라 응답이 없으면 약 110초 뒤 OS가 끊음). 값은 `world.cfg`·`gateway.cfg` | `C2WPing`(응답 없음), `W2GDisconnectClient` |

요청 결과는 결과 코드로 돌아갑니다(원본 `Shared/Schema/error.yml`, 생성된 `Src/Server/Common/Gen/Error.h`). 존 이동이 시작된 뒤 도착한 요청은 거절하지 않고,
떠나는 존이 World로 되돌려 보내 새 존에서 처리합니다. 그래서 이동하는 순간에 보낸 요청도 사라지지 않습니다.

---

## 성능과 문제 해결 기록 (Docs)

부하에서 찾은 병목과 고친 과정은 [Docs/](Docs/index.html)에 HTML로 따로 정리했습니다. 문서마다 **기존 문제 → 원인(이전 코드) → 개선(지금 코드) → 결과(측정 조건 포함)** 순서이고 구조 그림이 있습니다. 여기에는 한 줄 요약만 둡니다.
성능 개선은 개선 전 커밋을 같은 조건(봇 수, 시간, 설정, 측정 시점)으로 다시 재서 비교합니다. 부하 벤치는 `Tools/StressBot/bench.ps1`입니다.

| 문서 | 기존 문제 | 개선 | 결과 |
|---|---|---|---|
| [송신 묶기](Docs/send-batching.html) | 봇 500명에서 이동 확인이 최대 **187초** 늦음, World 메모리 **5.4GB** | 송신 묶기 + 이동 통지를 틱마다 받는 사람별 한 통 | 멈춤 **0**, World 메모리 **16MB**, CPU 시간 Gateway 477초 → 47초 |
| [시야 Near/Far](Docs/near-far.html) | 3x3 시야가 좁고, 5x5로 넓히면 받는 사람 **x2.36** | 바깥 테두리(Far)는 4틱에 한 번, 전투는 죽음·부활만 | 5x5를 보면서 받는 사람 **x0.57** (60.6 → 34.4명), 봇 500명 World CPU **x0.44** |
| [고스트](Docs/ghost.html) | 존 경계 바로 옆에서도 옆 존이 안 보이고, 건너면 한꺼번에 나타남 | 경계 띠 50 안의 유닛을 World 경유로 옆 존에 복제 | 지연 평균 **0.11ms**, p99 0.3~0.4ms(한 PC) |
| [클라이언트행 묶음](Docs/client-bundle.html) | 시야 통지가 받는 사람마다 한 frame 으로 Zone → World → Gateway 를 지나 World 가 초당 6만 frame 을 중계 | Zone 이 틱마다 Gateway 별 frame 하나로 묶고 World 는 풀지 않고 넘김 | 봇 300 World CPU **41 → 19%**, Gateway **41 → 17%**, µs/릴레이 **18.3 → 9.2** |
| [복사 비용·링크 봉투](Docs/copy-cost.html) | 패킷 안 목록·문자열을 핸들러에서 다시 복사, 같은 키 두 번 찾기 | `&&`로 받아 옮기기, `try_emplace`·`extract`, 링크마다 봉투 하나 | 측정 전 |

---

## 찾아 고친 버그

| 증상 | 원인 | 해결 |
|---|---|---|
| 같은 틱에 존에 들어왔다 바로 나간 유닛이 다음 틱에 해제된 메모리를 읽음 | 틱 끝 정리에서 파괴를 편입보다 먼저 해서, 바로 뒤 편입이 해제될 포인터를 넣음 | 편입을 먼저 확정한 뒤 파괴 |
| 존 이동 직후의 우편 변경이 새 존에 없음 | 떠나는 존이 이동 요청 뒤에도 변경을 처리해, 그 보고가 World의 스냅샷보다 늦게 도착 | 유닛 콘텐츠 잠금 + "이동 중" 요청은 World로 되돌려 새 존에서 처리 |
| 요청 직후 접속을 끊으면 그 변경이 DB에 안 남음 | 종료는 Gateway 링크로, 변경은 Zone 링크로 와서 TCP 두 개 사이의 순서가 없음 | 두 단계 퇴장(`Z2WLeaveZoneDone`을 받은 뒤 캐시 삭제) |
| 로그인 확정 순간 끊으면 존에 유령 플레이어가 남음 | 확정할 때 주인이 세션 id에서 `playerId`로 바뀌어, 옛 스레드의 종료와 새 스레드의 입장이 동시에 돎 | 플레이어마다 작은 잠금으로 "입장 전송"과 "퇴장 판단"을 한 줄로 세움 |
| 종료할 때 마지막 변경이 사라짐 | 네트워크를 먼저 멈추고 큐를 나중에 비움 | 종료 순서를 "일 주는 쪽 → 큐 → 송신 대기 → 네트워크"로 바꿈 |
| 로그인이 한 번이라도 있었으면 Ctrl+C로 World가 끝나지 않음 | DB 커넥션이 `thread_local` 객체라, 스레드 종료 과정(로더 락 안)에서 `SQLDisconnect`가 교착 | 커넥션은 풀이 소유하고, 레인이 모두 끝난 뒤 메인 스레드에서 닫음 |
| 봇 500명에서 이동 확인이 최대 187초 늦음 | 프레임마다 Post·WSASend, 이동 통지가 입력 × 보는 사람 수 | 송신 묶기 + 틱마다 받는 사람별 한 통([Docs](Docs/send-batching.html)) |

여러 AI 리뷰어(Codex, Claude)로 저장소를 교차 리뷰하고, 지적은 테스트로 사실인지 확인한 뒤 고쳤습니다.

---

## 코드 읽는 순서

| 순서 | 파일 | 볼 것 |
|---|---|---|
| 1 | [IoWorker.cpp](Src/Server/Core/Src/Network/IoWorker.cpp), [Session.cpp](Src/Server/Core/Src/Network/Session.cpp) | 워커마다 완료 포트 하나, 세션 어피니티, 송신 묶기 |
| 2 | [Pipeline/Types.h](Src/Server/Core/Src/Pipeline/Types.h) (`LaneIndexOf`), [LaneSet.h](Src/Server/Core/Src/Pipeline/LaneSet.h) | `ownerId` → 레인 배정 |
| 3 | [Task/UnitOfWork.h](Src/Server/Core/Src/Task/UnitOfWork.h), [MailModel.cpp](Src/Server/ZoneServer/Src/Player/MailModel.cpp) | 변경 기록과 역순 롤백, 모델이 Task를 남기는 방식 |
| 4 | [UnitContainer.cpp](Src/Server/ZoneServer/Src/Unit/UnitContainer.cpp), [Unit.h](Src/Server/ZoneServer/Src/Unit/Unit.h), [PlayerContents.cpp](Src/Server/ZoneServer/Src/Player/PlayerContents.cpp) | 병렬 틱, 컴포넌트 칸, 플레이어 모델 칸과 콘텐츠 파일 |
| 5 | [Zone.cpp](Src/Server/ZoneServer/Src/Zone/Zone.cpp) (`UpdateAoi`), [AoiGrid.cpp](Src/Server/ZoneServer/Src/Zone/AoiGrid.cpp) | 시야 Near/Far, 틱 끝 통지 묶기, 고스트 |
| 6 | [CombatResolver.cpp](Src/Server/ZoneServer/Src/Zone/CombatResolver.cpp) | 전투 2단계 |
| 7 | [WorldServer BasicProcessor.cpp](Src/Server/WorldServer/Src/Processor/BasicProcessor.cpp), [ZoneRegistry.cpp](Src/Server/WorldServer/Src/World/ZoneRegistry.cpp) | 존 이동 결정, 채널, 고스트 중계 |
| 8 | [DbProcessor.cpp](Src/Server/WorldServer/Src/Processor/DbProcessor.cpp) | 저장 프로시저 호출을 트랜잭션 하나로 실행하는 DB 레인 |

설계 근거(버린 대안, 측정 결과)는 소스 주석에 "왜"로 남겨 두었습니다.

---

## 코드 규칙 — 불변 규칙 세 개

소스 주석의 "불변 규칙 1·2·3"은 이것을 가리킵니다.

1. **`Src/Server/Core`는 콘텐츠를 모른다.** 게임을 아는 타입·분기·상수는 `Src/Server/Common`이나 각 서버에 둡니다.
2. **모델 메모리에 적용한 변경은 반드시 UnitOfWork에 Task로 남긴다.** Task 목록이 곧 "실제로 적용된 변경"이라,
   빠뜨리면 실패했을 때 되돌릴 수 없고 클라이언트가 서버와 다른 상태로 남습니다.
3. **사람에 묶인 일의 주인은 로그인 전에는 `clientSessionId`, 로그인 뒤에는 `playerId`다.**
   World와 Zone이 같은 값을 써야, 서버를 건너가는 메시지가 받는 쪽에서도 같은 레인으로 갑니다.

---

## 폴더 구성

| 폴더 | 내용 |
|---|---|
| `Src/Server/Core` | 게임을 모르는 정적 라이브러리(위 "Core에 있는 것"). 테스트 `Src/Server/Core/Tests/` |
| `Src/Server/Common` | 서버들이 공유하는 계약: 패킷, id, 에러 코드, 콘텐츠 상한, 전투 수치. 클라이언트와 같아야 하는 패킷·id·enum·상수는 `Gen/`(생성물, 손으로 고치지 않음) |
| `Src/Server/GatewayServer`, `WorldServer`, `ZoneServer` | 서버 실행 파일 세 개. 테스트 `GatewayServer/Tests`(설정·본문 상한·금지 패킷 끊기·접속 직후 시간 초과·World 끊기 지시), `WorldServer/Tests`, `ZoneServer/Tests`. 데이터 테이블 읽기는 `ZoneServer/Src/Data/`(생성물 `Gen/`) |
| `Src/Server/Sql` | 게임 DB(`game_db`) 테이블·저장 프로시저, 개발용 시드, 준비 스크립트. 설계는 [Src/Server/Sql/README.md](Src/Server/Sql/README.md) |
| `Src/Server/Config` | 서버 설정(스레드 수, 포트, 틱 주기, 시야, 고스트, 처치 즉시 지급). 빌드할 때 실행 파일 옆으로 복사됩니다 |
| `Src/Client` | 서버 확인용 Godot 4.7(.NET) 클라이언트 |
| `Shared/Schema` | 서버(C++)와 클라이언트·봇(C#)이 같이 쓰는 패킷·id·enum·상수·데이터 테이블 선언의 원본 yml. `Scripts\codegen.ps1`로 `Src/Server/Common/Gen/`·`Src/Server/ZoneServer/Src/Data/Gen/`·`Src/Client/Scripts/Net/Gen/`을 다시 만듭니다 |
| `Shared/Data` | 데이터 테이블 csv(존·몬스터·스폰·직업·기술·레벨). 서버와 클라이언트·봇이 같은 파일을 읽습니다 |
| `Scripts` | 서버 실행·종료, 부하 측정 결과 모으기(`perf.ps1`), 코드 생성(`codegen.ps1`), 기본 QA(`qa.ps1`), 교착 위험 잠금 모양 검사(`check-locks.mjs`) |
| `Tools/StressBot` | 부하 봇(.NET 콘솔)과 벤치 스크립트 |
| `Tools/CodeGen` | `Shared/Schema/*.yml` → C++·C# 코드 생성기(.NET 콘솔). 이름·값 중복, 타입 범위, 예약값, 목록·문자열 상한, 상한대로 채운 본문이 한 프레임(클라이언트가 보내는 패킷 64KB, 나머지 1MB)에 드는지, Task 종류마다 값 구조체가 있는지를 검사합니다. 패킷마다 같은 샘플을 두 언어로 직렬화해 바이트가 같은지 보는 테스트도 함께 생성합니다 |
| `Tools/ClientTests` | 클라이언트·봇 공용 코드 단위 테스트(MSTest) |
| `Docs` | 성능과 문제 해결 기록(HTML) |
| `.out` | 빌드 산출물(커밋하지 않음). 실행 파일·테스트·로그는 `.out\bin\x64\<구성>`, 중간 파일·vcpkg·.NET 도구 산출물도 여기 |

데이터 테이블(csv)을 읽는 코드도 `Shared/Schema/game-data.yml`에서 생성합니다. 열 타입·범위·선택 열·키 겹침·다른 표 참조(ref)를 선언하면
서버와 클라이언트·봇이 같은 검사와 같은 "파일:줄 열" 오류 문구로 읽습니다. 표 안 특수 검사와 표 사이 가공만 사람 코드(`OnLoaded`·`PostLoad` 훅)로 남습니다.
표를 늘릴 때는 yml에 표를 더하고 `Scripts\codegen.ps1`을 돌립니다.

---

## 빌드와 테스트

**Visual Studio 2026**("C++를 사용한 데스크톱 개발", MSVC v145)에서 `Src/Server/Server.slnx`를 열고 빌드합니다. 경고 0으로 빌드됩니다.

```bat
MSBuild.exe Src\Server\Server.slnx -p:Configuration=Release -p:Platform=x64 -m
```

산출물은 `.out\bin\x64\Release`에 생깁니다. 같은 빌드가 테스트 실행 파일 13개(Core 모듈 10개 + `GatewayTests`, `WorldTests`, `ZoneTests`)를 만듭니다.
gtest는 VS에 들어 있는 vcpkg가 받습니다. `DbTests`·`WorldTests`는 로컬 DB에 붙고, 못 붙으면 SKIPPED로 넘어갑니다.

빌드부터 잠금 모양 검사, 테스트 13개, 클라이언트·부하 봇 빌드, 클라이언트 테스트, 생성 코드가 yml 과 같은지 검사까지 한 번에 돌리려면(**.NET SDK**, **Node.js** 필요):

```bat
powershell -ExecutionPolicy Bypass -File Scripts\qa.ps1
```

---

## 실행

필요한 것: **SQL Server**(`127.0.0.1,1433`), **ODBC Driver 17 for SQL Server**, `sqlcmd`.

**1. DB 준비** — DB·로그인을 만들고 스키마와 시드를 넣습니다. 다시 돌려도 됩니다.

```bat
powershell -ExecutionPolicy Bypass -File Src\Server\Sql\setup-db.ps1
```

관리자 접속은 기본이 Windows 인증입니다. sa로 붙으려면 `-SaPassword <비밀번호>`, 다른 서버면 `-Server <주소>`를 줍니다.

**2. 서버 실행** — 서버 4개가 각자 콘솔 창으로 뜹니다(World → Zone 1,2 → Zone 3,4 → Gateway 순). 채널을 늘리려면 `-Channels N`.

```bat
powershell -ExecutionPolicy Bypass -File Scripts\start-servers.ps1
```

끌 때는 각 창에서 **Ctrl+C**(큐를 비우고 DB 쓰기를 마친 뒤 끝납니다). `Scripts\stop-servers.ps1`은 한꺼번에 강제로 내립니다.
포트는 클라이언트 9000, Gateway→World 9100, Zone→World 9200입니다. World의 내부 포트는 기본으로 `127.0.0.1`에만 열립니다.
서버·부하 봇·클라이언트를 한 번에 띄우는 데모는 `Scripts\demo.ps1`(`-Bots 50 -Minutes 15 -Name rockqoo`)이고, 몬스터 수는 `config\zone.cfg`의 `spawn.scale`(배수)로 바꿉니다.

> 소스와 준비 스크립트의 DB 계정(`game_db` / `0000`)은 **로컬 개발용 기본값**입니다. WorldServer는 환경 변수
> `GAME_SERVERS_DB_CONN`이 있으면 그 연결 문자열을 씁니다.

---

## 테스트 클라이언트와 부하 봇

`Src/Client/`는 서버가 실제로 도는지 눈으로 확인하는 클라이언트입니다(Godot 4.7 .NET, C#). 게임이 아니라 **검증 도구**입니다.
WASD 이동, 1·2·3·4 직업 기술(1이 기본 공격, 가장 가까운 몬스터), I 가방, M 우편, Enter 채팅, F2 자동 순회, F3 시야 격자 표시, F4 전투 표시, P PvP, 마우스 휠 확대/축소입니다.
다른 존의 유닛(고스트)은 이름 앞에 `[존 N]`이 붙습니다.

```bat
godot --headless --path Src/Client -- --name=bot1 --auto --tour --quit-after=20
godot --path Src/Client -- --name=shot --auto --goto=196,312 --shot=boundary.png --shot-after=30 --quit-after=35   # 경계까지 걸어가 화면 저장(Src/Client/boundary.png)
```

끝날 때 `[client] 요약 ...` 한 줄(존 순회, 핸드오프 수, 본 몬스터·고스트 수, 공격·처치, 경험치·레벨, 주운 골드·가방)을 남깁니다.

`Tools/StressBot`은 수백 연결로 이동·전투·룻 줍기를 하는 부하 봇입니다. 자기 이동 확인이 3초 넘게 안 오면 `STALL`로 세고,
끝에 봇이 받은 골드·아이템 합을 찍어 `check-db.ps1`의 DB 합과 비교합니다. 봇도 클라이언트와 같은 주기로 ping을 보내고,
`--idle=N`(앞 N명은 ping만 보내는 조용한 봇)·`--no-ping`(시간 초과 확인용)을 줄 수 있습니다.
같은 계정의 앞선 접속이 남아 있어 306을 받으면 0.5초 뒤 같은 연결로 다시 로그인합니다(집계 `loginRetries`). 같은 `--prefix`로 두 번 겹쳐 돌리면 뒤 실행이 앞 실행을 밀어내고 들어갑니다.

```bat
dotnet run -c Release --project Tools/StressBot -- --bots=200 --duration=300
```

### 부하 측정

서버 지표는 기본으로 꺼져 있고(꺼져 있으면 계수기마다 켜짐 표시 읽기와 분기 하나, 원자 더하기·시계 읽기 없음 -- 남는 것은 지역 변수 더하기 몇 개) 설정 `intervals.perf_ms`(gateway·world·zone.cfg, 0 = 끔, 켜면 100~60000)를 주면
그 주기로 이름 붙은 지표 스레드(`Perf`)가 `[Perf]` 줄을 로그 파일에 남깁니다(콘솔 창에는 찍지 않습니다. 회차마다 로그를 비워 강제 종료돼도 끝난 회차 줄은 남습니다).
프로세스·스레드별 CPU와 문맥 전환(패킷당 문맥 전환 포함), 레인 대기·처리 시간 P99·Max와 깨어난 뒤 하나만 처리하고 다시 잠든 횟수·비율(SingleWakes·SingleWakePct), 위치별 할당 수(`perf.count_allocs`, 스레드마다 다른 칸에 원자 증가 하나),
World·Gateway 릴레이 패킷 수, 존 틱 시간·밀림과 이동 1건당 받은 사람 수입니다. 켜면 10초 통계 대신 이것만 찍습니다(필드 뜻은 [부하 측정 지표](Docs/perf-metrics.html)).
봇은 측정 모드 `--mode=gather`(전원 한곳 + 1초마다 이동 + 2초마다 채팅, 받는 쪽 채팅 지연 P50/P99)·`handoff`(전원 동시 존 이동 지연)·`login`(기존 계정 동시 4 로그인, 초당 로그인 수)이 있습니다.
`--duration`은 준비(전원 입장, gather·handoff는 모이는 곳 도착, login은 계정 만들기)가 끝난 뒤의 측정 시간이고, 봇이 그 시작·끝을 벽시계 시각 줄(`[stress] measure-start`·`measure-end`)로 남기며 지연 표본은 그 안에서만 셉니다.
`Scripts/perf.ps1`이 지표를 켠 설정 사본으로 서버를 새로 띄워 봇을 돌리고, 그 실행의 로그·`[Perf]` 줄·봇 출력·1초마다 프로세스 자원을 `.perf/<시각>/<모드>/`에 모읍니다(`idle` = 봇 0, `memory` = 봇 0·100·300별 Private Bytes).
요약(`summary.txt`, `perf.log`)은 측정 구간 안의 `[Perf]` 회차와 자원 표본만 쓰고, 한 모드가 실패해도 결과를 남기고 다음 모드를 돕니다.

```bat
powershell -ExecutionPolicy Bypass -File Scripts\perf.ps1 -Mode gather,handoff,login,idle,memory -Bots 50 -Duration 30
```

---

## 알고 있는 한계

물어보시면 설명드릴 수 있습니다.

- **인증이 단순합니다.** 비밀번호만 확인하고, 없는 계정은 그 자리에서 만듭니다. 세션 토큰이 없습니다. 같은 계정으로 다시 로그인하면 앞 접속을 끊고, 그 퇴장이 끝날 때까지는 "잠시 뒤 다시"(306)로 거절합니다(클라이언트·부하 봇은 0.5초 뒤 같은 연결로 자동으로 다시 보내 들어감).
- **Gateway를 여러 대 띄울 수 없습니다.** 세션 id가 프로세스마다 1부터 시작해 라우팅 키가 겹칩니다.
- **큐에 상한이 없습니다.** 과부하가 오래 이어지면 메모리가 계속 늘어납니다. 세션 송신 버퍼도 같습니다(역압 미구현).
- **DB 쓰기는 메모리를 권위로 봅니다.** World 캐시에 먼저 반영하고 DB에 씁니다. 연결 끊김·교착·타임아웃은 세 번까지
  다시 시도하지만, 그래도 실패하면 되돌리지 않고 Error 로그만 남깁니다.
- **Windows 전용입니다.** 네트워크가 IOCP이고 비밀번호 해시가 Windows CNG를 씁니다. 네트워크는 `Src/Server/Core/Src/Network` 안에
  갇혀 있어 Linux로 옮기려면 이 폴더를 epoll로 다시 쓰면 됩니다.
- **우편함 페이징이 없습니다.** 존에 들어갈 때 우편을 패킷 하나(1MB)에 담을 만큼만 최신순으로 싣습니다.
- **서버 간 링크를 다시 잇지 않고, 인증도 없습니다.** 기동 때 한 번 연결하고, World의 내부 포트는 루프백에만 엽니다.
- **이동 검증은 존 서버가 받은 시각 기준입니다.** 패킷에 클라이언트 시각이 없어, 네트워크·Gateway·World 지연으로 몰려 온 이동은 예산 상한(1초치)까지만 받아 줍니다(존의 BASIC 레인 대기는 받은 시각으로 재므로 빠집니다). 존 이동이 1.2초보다 오래 걸리면 새 존의 첫 이동이 한 번 보정됩니다(새 존은 경계 밖 첫 요청 좌표에서 잽니다). 여유(1.2배) 안의 빠르기는 통과하고, 거절이 쌓여도 로그만 남기고 끊지 않습니다(누적 횟수로 차단은 아직 없음). 클라이언트는 보정을 받으면 보간 없이 그 자리로 옮깁니다. 존 이동 대기 중 떠나는 존이 보낸 보정은 새 존의 보정 기다림으로 넘어가지 않습니다(존 이동 패킷에 싣지 않음). 그 보정이 새 존 입장 뒤에 닿으면 클라이언트가 보정 좌표를 다시 보내 새 존이 그 자리로 뒤로 받아들이거나(예산 안), 새 존이 한 번 더 보정해 맞춥니다(누적 +1). 고리에 갇히지는 않습니다(`MoveRequestTest.CorrectionFromTheZoneBeingLeftSettlesInTheNewZoneWithAtMostOneMoreCorrection`).
- **몬스터는 아직 경계 너머를 때리지 않습니다.** 플레이어는 경계 너머 고스트를 때릴 수 있지만(원래 존이 판정), 몬스터가 경계 너머 플레이어를 때리는 방향(보스 광역 포함)은 다음 단계입니다.
- **HP는 존을 옮기면 다시 찹니다.** 전투 상태를 핸드오프에 싣지 않습니다.
- **재접속 유예가 없습니다.** 연결이 끊기면(시간 초과 포함) World가 바로 퇴장을 시작합니다. 같은 계정으로 다시 로그인하면 앞 퇴장이 끝날 때까지(보통 왕복 한 번) 잠시 거절합니다.
- **로그인하지 않고 ping 만 보내는 연결은 끊지 않습니다.** 무패킷 시간 초과는 조용한 연결만 정리합니다. 직업 고르기 화면에 사람이 머무는 것과 구별하지 않으므로, 로그인 완료 시한은 두지 않았습니다.

### 알려진 경합 하나

| 경합 | 결과 | 고치는 방향 |
|---|---|---|
| 우편 추가 직후 같은 우편의 만료 | 추가는 BASIC 레인, 만료는 TICK 레인에서 보고되어 World가 삭제를 먼저 받으면 거절합니다. 다음 입장 때 다시 실려 와 만료되며 맞춰집니다(일시적) | 변경과 보고를 같은 직렬화 경계 안에 두거나, 플레이어별 순번으로 World에서 순서를 복원 |

---

## 라이선스

학습과 포트폴리오 용도입니다.
