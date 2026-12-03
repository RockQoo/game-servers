# game-servers

C++23과 Windows IOCP로 만든 **분산 게임 서버**입니다. 외부 라이브러리 없이 표준 C++와 Windows API만 씁니다.

MMORPG 서버를 프로세스 세 종류(Gateway / World / Zone)로 단순화하고, 한 가지 질문에
집중했습니다.

> **게임 상태를 락 없이, 그러면서도 멀티스레드로 처리하려면 어떻게 나눠야 하는가?**

답은 "락을 없앤다"가 아니라 **"락이 필요한 자리를 세어서 줄인다"** 입니다. 데이터마다
누가 만지는지를 따져 세 가지 방법 중 하나를 골랐습니다.

| 방법 | 쓰는 자리 | 예 |
|---|---|---|
| ① 레인 어피니티 | 주인이 분명한 데이터 | 플레이어의 지갑, 유닛의 위치, **세션의 소켓 상태** |
| ② 스냅샷 전달 | 다른 레인이 읽어야 하는 것 | 틱이 도는 유닛 목록, 브로드캐스트 대상 목록 |
| ③ 명시적 락(`RwLocked`) | 주인을 가로질러 읽는 자리 | World의 접속자 표, 존 링크 표 |

| | |
|---|---|
| **언어 / 빌드** | C++23(`/std:c++23`), MSVC v145, x64 전용, `.vcxproj` |
| **규모** | C++ 소스 176개, 프로젝트 5개(정적 라이브러리 2 + 서버 실행 파일 3) |
| **외부 의존성** | 없음. 네트워크는 IOCP 직접 구현, DB는 SQL Server(ODBC) |
| **함께 넣은 것** | DB 스키마·저장 프로시저와 준비 스크립트(`Sql/`), 서버 확인용 Godot 클라이언트(`Client/`) |

## 이 프로젝트에서 보여 드리고 싶은 것

| 역량 | 어디서 볼 수 있나 |
|---|---|
| **락을 줄이는 동시성 설계** | 메시지마다 주인(`ownerId`)을 정해 같은 주인은 같은 스레드에서만 처리합니다. 네트워크도 같은 원칙으로 세션을 I/O 스레드 하나에 묶었습니다 → [핵심 설계 1·2·6](#핵심-설계) |
| **IOCP 네트워크 직접 구현** | 워커마다 완료 포트 하나, AcceptEx/ConnectEx, 부분 송신, 수명 관리 → [6. 네트워크](#6-네트워크-io-스레드마다-완료-포트-하나) |
| **프로세스를 넘는 순서 보장** | 스레드 하나 안의 순서만으로는 부족한 순간(존 이동, 로그인 직후 종료, 요청 직후 종료)을 찾아 하나씩 막았습니다 → [핵심 설계 5](#5-떠나는-순간의-순서를-지킨다--콘텐츠-잠금과-두-단계-퇴장) |
| **메모리 우선 + 트랜잭션 일관성** | 메모리에서 먼저 확정하고 응답한 뒤, 변경 묶음 하나를 DB 트랜잭션 하나로 씁니다. 실패하면 역순으로 되돌립니다 → [핵심 설계 3·4](#3-변경은-unitofwork로-기록하고-실패하면-역순으로-되돌린다) |
| **측정으로 확인** | 우편 5만 건 유실 0, 1,000세션 왕복 불일치 0, 이동 통지 도달률 1.0. 적체 로그로 실제 병목을 찾았습니다 → [검증과 측정](#검증과-측정) |
| **버그를 찾아 고치는 과정** | 교차 코드 리뷰를 세 번 돌려 동시성 버그 60건을 고쳤고, 종료 경로의 교착도 재현해서 고쳤습니다 → [찾아 고친 버그](#찾아-고친-버그) |
| **한계를 아는 것** | 아직 못 한 것과 고치는 방향을 숨기지 않고 적었습니다 → [알고 있는 한계](#알고-있는-한계) |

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
| **Gateway** | 클라이언트 접속을 받아 World로 중계. 게임 로직 없음 | I/O 2 |
| **World** | 로그인, "누가 어느 존에 있나" 관리, 존 이동 결정, DB 관문 | I/O 2 · Basic 8 · Db 4 · Timer 1 |
| **Zone** | 존과 플레이어의 권위 상태(이동, 우편, 재화) | I/O 2 · LB 2 · Basic 8 · Tick(존마다 1) · Broadcast 4 · Timer 1 |

Zone은 두 프로세스로 띄워 맵을 2×2 존으로 나눕니다.

```
 y:[100,200)   존 1   존 2      ← ZoneServer.exe 1,2
 y:[0,100)     존 3   존 4      ← ZoneServer.exe 3,4
               x:[0,100)  x:[100,200)
```

존 경계를 넘는 이동은 **재접속 없이** 넘어갑니다. Zone이 경계를 넘었다고 World에 알리면,
World가 좌표로 새 존을 찾아 그 존으로 플레이어 상태를 보내고, 떠난 존에는 퇴장을 알립니다.
같은 프로세스 안의 이동(1↔2)도 지름길 없이 같은 경로를 탑니다. 세로 이동(1↔3)은 프로세스(TCP 링크)를 넘습니다.

---

## 기능

| 기능 | 흐름 | 패킷 |
|---|---|---|
| 로그인 · 자동 가입 | World가 DB에서 계정을 찾고, 없으면 만든 뒤 우편·재화를 읽어 캐시하고 존에 입장시킵니다. 비밀번호는 PBKDF2 해시 | `C2WLogin` → `W2CLogin`, `W2ZEnterZone` |
| 이동 · 채팅 | 존이 받아 같은 존 전원에게 알립니다. 위치 확정과 경계 판정은 존 틱(100ms)이 합니다 | `C2ZMove`, `C2ZChat` → `Z2CMoveNotify`, `Z2CChatNotify` |
| 존 이동(핸드오프) | 경계를 넘으면 존 → World → 새 존. 클라이언트는 새 zoneId만 통지받습니다 | `Z2WZoneTransfer` → `W2ZEnterZone` + `W2ZLeaveZone` |
| 우편 추가 · 삭제 · 만료 | 존이 메모리를 바꾸고 UnitOfWork로 World에 올리면, World가 캐시에 반영하고 DB에 씁니다. 만료는 존 틱이 처리합니다 | `C2ZMailAdd`, `C2ZMailDel` → `Z2CTaskResult`, `Z2WUnitOfWorkStream` |
| 우편 구매(재화 차감) | 우편 지급과 골드 차감이 한 트랜잭션입니다. 가격은 서버가 정하고, 잔액이 모자라면 먼저 넣은 우편을 역순으로 되돌립니다 | `C2ZMailBuy` |

요청 결과는 결과 코드로 돌아갑니다(`Server/Common/Src/ErrorCode.h`). 존 이동이 시작된 뒤 도착한
요청은 거절하지 않습니다. 떠나는 존이 World로 되돌려 보내면 World가 이동을 마친 뒤 새 존으로 다시
넣습니다(`Z2WBouncedClientPacket`). 그래서 이동하는 순간에 보낸 요청도 사라지지 않습니다.

---

## 핵심 설계

### 1. 모든 일은 주인(`ownerId`)을 갖는다

메시지마다 주인이 있고, **같은 주인의 메시지는 항상 같은 레인**(스레드 하나 + 큐 하나)으로
갑니다(`hash(ownerId) % laneCount`). 그래서 한 사람의 패킷은 겹치지 않고 보낸 순서대로
처리되고, 그 사람의 상태에는 락이 필요 없습니다.

- 사람에 묶인 일: 로그인 전에는 클라이언트 세션 id, 로그인 뒤에는 `playerId`. World든 Zone이든
  같은 값을 씁니다. 세션 id로 두면 재접속할 때마다 주인이 바뀌어 같은 계정의 일이 다른
  레인으로 흩어집니다.
- 사람이 아닌 일: 존 틱은 존 번호, 브로드캐스트는 `zoneId`, 서버 간 링크는 링크 세션 id가
  주인입니다. 주인이 없는 일은 만들지 않습니다.

### 2. 존은 레인 다섯 개로 나눈다

`LB`(수신 분배) → `BASIC`(패킷 처리) → `TICK`(존 틱) → `BROADCAST`(주변 통지) → `TIMER`.
요청, 확정, 발송이 서로 다른 레인에서 일어나므로 느린 발송이 패킷 처리를 막지 않습니다.
유닛 틱만 `std::execution::par`로 병렬로 돌고, 이때는 레인 밖 스레드를 씁니다.

### 3. 변경은 UnitOfWork로 기록하고, 실패하면 역순으로 되돌린다

모델(우편함, 지갑)의 메모리를 바꾸면 그 변경을 반드시 UnitOfWork에 Task로 남깁니다.
**UnitOfWork 하나 = DB 트랜잭션 하나**입니다. 우편 구매처럼 모델 두 개에 걸친 변경이 중간에
실패하면 남긴 Task를 역순으로 되돌립니다. 커밋을 깜빡할 수 없게 소멸자가 처리합니다.

### 4. id는 DB가 아니라 서버가 정한다 (`RUID`)

메모리에서 먼저 확정하고 응답한 뒤 DB에 쓰는 구조라, DB의 `IDENTITY`로는 응답에 담을 id가
없습니다. `[시각 41비트][노드 10비트][시퀀스 12비트]`로 전역 유일하고 시간순으로 늘어납니다.
클러스터 인덱스 단편화를 실제로 측정했습니다(단일 노드 0.43%).

### 5. 떠나는 순간의 순서를 지킨다 — 콘텐츠 잠금과 두 단계 퇴장

레인이 지키는 것은 **같은 레인에 들어온 뒤의 순서**뿐입니다. 서로 다른 TCP 링크나 다른 레인에서
나가는 일 사이의 순서는 따로 맞춰야 합니다. 사람이 존을 떠나는 두 순간이 그렇습니다.

| 순간 | 막지 않으면 | 어떻게 막았나 |
|---|---|---|
| 존 이동을 요청한 뒤 | 떠나는 존이 그 사이 처리한 우편 변경이 World의 스냅샷보다 늦게 도착해, 도착한 존은 그 변경을 모른 채 시작 | 유닛마다 **콘텐츠 잠금**(`shared_mutex`). 변경(UnitOfWork)은 열 때부터 전송을 마칠 때까지 공유로 쥐고, 이동 요청은 독점으로 쥔 채 보냅니다. 요청 뒤에 도착한 요청은 "이동 중"을 보고 처리하지 않고 World로 되돌려 보냅니다 |
| 로그인 확정 직후 접속 종료 | 확정 순간 주인이 세션 id에서 playerId로 바뀌어, 옛 레인의 접속 종료와 새 레인의 존 배정이 동시에 돌면 존에 유령이 남음 | PlayerInfo의 작은 잠금으로 "존 입장 전송"과 "퇴장 판단·전송"을 한 줄로 세웁니다. 종료가 먼저면 배정이 멈추고, 배정이 먼저면 종료가 그 존으로 퇴장을 보냅니다 |
| 요청 직후 접속 종료 | 종료는 Gateway 링크로, 마지막 변경은 Zone 링크로 와서 종료가 먼저 처리되면 World가 캐시를 지워 그 변경이 DB에 남지 않음 | **두 단계 퇴장.** World는 종료를 받으면 존에 퇴장만 지시하고, 존이 그 사람의 변경을 다 보낸 뒤 보내는 `Z2WLeaveZoneDone`을 받고서 캐시를 지웁니다 |

코드: [Unit.h](Server/ZoneServer/Src/Unit/Unit.h)(`LockContentShared`), [TickProcessor.cpp](Server/ZoneServer/Src/Processor/TickProcessor.cpp)(`RequestZoneTransfer`),
[ZoneProcessor.cpp](Server/ZoneServer/Src/Processor/ZoneProcessor.cpp)(`HandleLeaveZone`), [BasicProcessor.cpp](Server/WorldServer/Src/Processor/BasicProcessor.cpp)(`HandleClientDisconnected`, `HandleLeaveZoneDone`).

### 6. 네트워크: I/O 스레드마다 완료 포트 하나

IOCP 위에 직접 만들었습니다(`Server/Core/Src/Network`). 레인과 같은 원칙을 소켓에도 적용한 것이 요점입니다.

| 결정 | 이유 |
|---|---|
| **워커(`IoWorker`)마다 완료 포트 하나 + 스레드 하나** | 세션은 생성될 때 워커 하나에 라운드로빈으로 묶이고, 그 세션의 수신·송신 완료는 늘 그 스레드에서만 돕니다. 그래서 세션의 버퍼·송신 큐·닫힘 상태에 락이 없습니다 |
| **다른 스레드의 송신은 그 워커로 넘긴다** | 레인 스레드가 `SendPacket`을 부르면 프레임을 `PostQueuedCompletionStatus`로 세션의 워커에 넘기고, 실제 `WSASend`는 워커가 합니다. 소켓을 만지는 스레드가 늘 하나입니다 |
| **작업 객체(`IoOperation`)가 `OVERLAPPED`를 상속** | 완료가 오면 `OVERLAPPED*`를 그대로 작업으로 바꿔 가상 함수 `Complete`를 부릅니다. 걸려 있는 동안은 작업이 세션의 `shared_ptr`를 쥐어, 마지막 완료가 돌아오기 전에 세션이 해제되지 않습니다 |
| **AcceptEx·ConnectEx** | 리스너마다 AcceptEx 하나를 걸어 두고, 완료되면 `SO_UPDATE_ACCEPT_CONTEXT` 후 다음 것을 겁니다. 실패하면 100ms 뒤 다시 겁니다. 서버 간 링크는 ConnectEx(먼저 bind)로 붙고 실패하면 2초 뒤 다시 시도합니다 |
| **부분 송신 처리** | `WSASend`가 일부만 보내면 남은 위치(`sendOffset_`)부터 다시 보냅니다. 송신은 한 번에 하나만 걸어 순서를 지킵니다 |
| **타이머: 고해상도 대기 타이머 + 스레드풀 대기** | 처음엔 스레드풀 타이머를 썼는데, 해상도가 15.6ms라 10ms 존 틱이 계속 밀렸습니다("타이머가 밀림" 경고 181회). `CREATE_WAITABLE_TIMER_HIGH_RESOLUTION` 타이머로 바꿔 0회가 됐습니다 |

**버린 대안**: 완료 포트 하나를 모든 스레드가 공유하는 방식이 더 흔합니다. 바쁜 스레드를 피해
완료가 자동으로 나뉘는 장점이 있지만, 같은 세션의 완료가 여러 스레드에서 돌 수 있어 세션마다
락(또는 직렬화 장치)이 필요합니다. 이 프로젝트는 "주인을 정해 락을 없앤다"가 원칙이라 어피니티를
택했고, 대가로 한 워커에 바쁜 세션이 몰리면 다른 워커가 나눠 받지 못합니다. 게임 서버의 세션은
수가 많고 각자 가벼워 라운드로빈만으로도 고르게 나뉜다고 판단했습니다.

코드 읽는 순서: [IoWorker.cpp](Server/Core/Src/Network/IoWorker.cpp)(완료 루프) →
[Session.cpp](Server/Core/Src/Network/Session.cpp)(`DoRead`/`DoWrite`/`HandleClose`) →
[Listener.cpp](Server/Core/Src/Network/Listener.cpp)(AcceptEx) → [Connector.cpp](Server/Core/Src/Network/Connector.cpp)(ConnectEx).

---

## 찾아 고친 버그

기능을 다 만든 뒤 AI 코드 리뷰어 10개(Codex 5회, Claude 5회)로 저장소 전체를 리뷰했습니다. 같은 지적끼리
묶고, 그 지적을 놓친 리뷰어에게 동의하는지 다시 물어 **10개가 모두 인정한 것만** 고쳤습니다. 고친 뒤 다시
리뷰하는 과정을 세 번 반복했습니다. (이 리뷰는 네트워크를 IOCP로 바꾸기 전에 했습니다.)

| 회차 | 지적 | 10개 모두 인정해 고침 |
|---|---|---|
| 1 | 31 | 21 |
| 2 | 39 | 24 |
| 3 | 37 | 15 |

1회차는 테스트 도구·문서에 대한 지적 13건을 빼고 셌습니다. 고친 버그 중 대표적인 것은 이렇습니다.

| 증상 | 원인 | 해결 |
|---|---|---|
| 같은 틱에 존에 들어왔다 바로 나간 유닛이 다음 틱에 해제된 메모리를 읽음 | 틱 끝 정리에서 파괴를 편입보다 먼저 해서, 아직 목록에 없던 유닛은 지워지지 않고 바로 뒤 편입이 해제될 포인터를 넣음 | 편입을 먼저 확정한 뒤 파괴(가져오는 순서도 정리해 같은 틱의 입장·퇴장이 함께 처리되게 함) |
| 존 이동 직후의 우편 변경이 새 존에 없음 | 떠나는 존이 이동 요청 뒤에도 변경을 처리해, 그 보고가 World의 스냅샷보다 늦게 도착 | 유닛 콘텐츠 잠금(`shared_mutex`) + "이동 중" 요청은 World로 되돌려 새 존에서 처리 |
| 요청 직후 접속을 끊으면 그 변경이 DB에 안 남음 | 종료는 Gateway 링크로, 변경은 Zone 링크로 와서 TCP 두 개 사이의 순서가 없음 | 두 단계 퇴장(`Z2WLeaveZoneDone`을 받은 뒤 캐시 삭제) |
| 로그인 확정 순간 끊으면 존에 유령 플레이어가 남음 | 확정할 때 주인이 세션 id에서 `playerId`로 바뀌어, 옛 스레드의 종료와 새 스레드의 입장이 동시에 돎 | 플레이어마다 작은 잠금으로 "입장 전송"과 "퇴장 판단"을 한 줄로 세움 |
| 종료할 때 마지막 변경이 사라짐 | 네트워크를 먼저 멈추고 큐를 나중에 비움. 큐마다 자기만 비면 나가서, 다른 큐가 넘긴 메시지가 남음 | 종료 순서를 "일 주는 쪽 → 큐 → 송신 대기 → 네트워크"로 바꿈. 프로세스 전체가 빌 때까지 기다림(상한 3초) |
| **로그인이 한 번이라도 있었으면 Ctrl+C로 World가 끝나지 않음** | DB 커넥션이 `thread_local` 객체라, DB 레인 스레드가 끝날 때 그 소멸자가 ODBC 연결을 닫음. Windows는 이 소멸자를 스레드 종료 과정(로더 락 안)에서 불러 `SQLDisconnect`가 교착 | 커넥션은 풀이 소유하고 `thread_local`에는 포인터만 둠. 레인이 모두 끝난 뒤 메인 스레드에서 닫음 |

마지막 버그는 IOCP 교체 뒤 종료 경로를 손으로 확인하다 찾았습니다. 단계마다 로그를 넣어 Db 레인 join에서
멈추는 것을 좁혔고, 고치기 전 3/3 멈춤 → 고친 뒤 4/4 약 1초 종료로 확인했습니다.

10개가 모두 인정하지는 않은 지적(성능 개선, 아주 좁은 조건)은 고치지 않았습니다. 그중 남아 있는 경합
하나는 [알고 있는 한계](#알려진-경합-하나)에 적었습니다.

---

## 코드 읽는 순서

| 순서 | 파일 | 볼 것 |
|---|---|---|
| 1 | [Server/Core/Src/Network/IoWorker.cpp](Server/Core/Src/Network/IoWorker.cpp), [Session.cpp](Server/Core/Src/Network/Session.cpp) | 워커마다 완료 포트 하나, 세션 어피니티, 송수신 |
| 2 | [Server/Core/Src/Pipeline/Types.h](Server/Core/Src/Pipeline/Types.h) (`LaneIndexOf`), [LaneSet.h](Server/Core/Src/Pipeline/LaneSet.h) | `ownerId` → 레인 배정, 레인 하나 = 스레드 하나 + 큐 하나 |
| 3 | [Server/Core/Src/Task/UnitOfWork.h](Server/Core/Src/Task/UnitOfWork.h) | 변경 기록과 역순 롤백 |
| 4 | [Server/ZoneServer/Src/Player/MailModel.cpp](Server/ZoneServer/Src/Player/MailModel.cpp) | 모델이 Task를 남기는 방식 |
| 5 | [Server/ZoneServer/Src/Unit/UnitContainer.cpp](Server/ZoneServer/Src/Unit/UnitContainer.cpp) | 병렬 틱과 스냅샷 |
| 6 | [Server/Core/Src/Thread/RwLocked.h](Server/Core/Src/Thread/RwLocked.h) | 락이 필요한 자리에 쓰는 래퍼 |
| 7 | [Server/WorldServer/Src/Processor/BasicProcessor.cpp](Server/WorldServer/Src/Processor/BasicProcessor.cpp) | 존 이동 결정 |
| 8 | [Server/WorldServer/Src/Processor/DbProcessor.cpp](Server/WorldServer/Src/Processor/DbProcessor.cpp) | 모인 저장 프로시저 호출을 트랜잭션 하나로 실행하는 DB 레인 |

설계 근거(버린 대안, 측정 결과)는 소스 주석에 "왜"로 남겨 두었습니다.

---

## 코드 규칙 — 불변 규칙 세 개

소스 주석의 "불변 규칙 1·2·3"은 이것을 가리킵니다.

1. **`Server/Core`는 콘텐츠를 모른다.** 게임을 아는 타입·분기·상수는 `Server/Common`이나 각
   서버에 둡니다. 그래서 Core는 다른 서버에 그대로 가져다 쓸 수 있습니다.
2. **모델 메모리에 적용한 변경은 반드시 UnitOfWork에 Task로 남긴다.** Task 목록이 곧 "실제로
   적용된 변경"이라, 빠뜨리면 실패했을 때 되돌릴 수 없고 클라이언트가 서버와 다른 상태로 남습니다.
3. **사람에 묶인 일의 주인은 로그인 전에는 `clientSessionId`, 로그인 뒤에는 `playerId`다.**
   World와 Zone이 같은 값을 써야, 서버를 건너가는 메시지가 받는 쪽에서도 같은 레인으로 갑니다.

---

## 폴더 구성

| 폴더 | 내용 |
|---|---|
| `Server/Core` | 네트워크(IOCP), 메시지 파이프라인(레인), UnitOfWork, 로그, 타이머. **게임 콘텐츠를 모르는** 정적 라이브러리 |
| `Server/Common` | 서버들이 공유하는 계약: 패킷 정의, id 타입, 에러 코드 |
| `Server/GatewayServer`, `WorldServer`, `ZoneServer` | 서버 실행 파일 세 개 |
| `Sql` | 게임 DB(`game_db`) 테이블·저장 프로시저, 개발용 시드, 준비 스크립트(`setup-db.ps1`). 설계는 [Sql/README.md](Sql/README.md) |
| `config` | 서버 설정(스레드 수, 포트, 틱 주기). 빌드할 때 실행 파일 옆으로 복사됩니다 |
| `scripts` | 서버 4개 실행·종료 스크립트 |
| `Client` | 서버 확인용 Godot 4.7(.NET) 클라이언트. 아래 "테스트 클라이언트" 참고 |
| `Directory.Build.props` | include 경로와 출력 경로의 기준(`$(RepoRoot)`) |

부하 도구(`StressClient`)와 패킷 REPL(`ProtocolClient`)은 따로 만들어 검증에 썼지만 이 제출본에는 넣지 않았습니다.
소스 주석에 그 이름이 나오는 것은 그 때문입니다.

---

## 빌드

**Visual Studio 2026**("C++를 사용한 데스크톱 개발", MSVC v145)에서 `Server/Server.slnx`를 열고
빌드합니다. 명령줄에서는 다음과 같습니다. 경고 0으로 빌드됩니다.

```bat
MSBuild.exe Server\Server.slnx -p:Configuration=Release -p:Platform=x64 -m
```

산출물은 `bin\x64\Release\`에 생깁니다. 루트의 `Directory.Build.props`가 include 경로와 출력
경로의 기준(`$(RepoRoot)`)을 정하므로 폴더 구조를 그대로 두고 빌드해야 합니다. 빌드에는 DB가 필요 없습니다.

---

## 실행

필요한 것: **SQL Server**(로컬 또는 컨테이너, `127.0.0.1,1433`), **ODBC Driver 17 for SQL Server**, `sqlcmd`.

**1. DB 준비** — DB·로그인을 만들고 스키마와 시드(계정 2만여 건)를 넣습니다. 다시 돌려도 됩니다.

```bat
powershell -ExecutionPolicy Bypass -File Sql\setup-db.ps1
```

관리자 접속은 기본이 Windows 인증입니다. sa로 붙으려면 `-SaPassword <비밀번호>`, 다른 서버면 `-Server <주소>`를 줍니다.

**2. 서버 실행** — 서버 4개가 각자 콘솔 창으로 뜹니다(World → Zone 1,2 → Zone 3,4 → Gateway 순).

```bat
powershell -ExecutionPolicy Bypass -File scripts\start-servers.ps1
```

손으로 띄우려면 `bin\x64\Release\`에서 같은 순서로 `WorldServer.exe`, `ZoneServer.exe 1,2`, `ZoneServer.exe 3,4`,
`GatewayServer.exe`를 실행합니다. 끌 때는 각 창에서 **Ctrl+C**(큐를 비우고 DB 쓰기를 마친 뒤 끝납니다).
`scripts\stop-servers.ps1`은 한꺼번에 강제로 내립니다.

포트는 클라이언트 9000, Gateway→World 9100, Zone→World 9200입니다. World의 내부 포트는 기본으로
`127.0.0.1`에만 열립니다(`config/world.cfg`의 `ports.bind_address`). 다른 설정 파일로 띄우려면 경로를
인자로 줍니다(`ZoneServer.exe 1,2 D:\configs\zone-test.cfg`).

> 소스와 준비 스크립트의 DB 계정(`game_db` / `0000`)은 **로컬 개발용 기본값**입니다. WorldServer는 환경 변수
> `GAME_SERVERS_DB_CONN`이 있으면 그 연결 문자열을 씁니다.

---

## 테스트 클라이언트

`Client/`는 서버가 실제로 도는지 눈으로 확인하는 최소 클라이언트입니다(Godot 4.7 .NET, C#). 게임이 아니라
**검증 도구**라 서버 기능 중 로그인·이동·존 이동·채팅만 다룹니다.

| 화면에서 보이는 것 | 확인하는 서버 동작 |
|---|---|
| HUD의 "서버 확인 좌표" | 이동(`C2ZMove`)이 존을 거쳐 `Z2CMoveNotify`로 돌아옴 |
| 존 경계를 넘을 때 뜨는 알림 | 핸드오프 후 `Z2CEnterZoneNotify`가 새 존 번호로 옴. 세로 이동은 "다른 ZoneServer 프로세스로 핸드오프"로 표시 |
| 다른 플레이어 캐릭터(창 여러 개) | 같은 존 브로드캐스트. 다른 존으로 가면 사라지고, 같은 존에 오면 나타남 |
| 같은 존 채팅, 왕복 시간(ms) | `C2ZChat` 브로드캐스트, `C2ZEcho` 왕복 |

Godot 4.7 .NET에서 `Client/project.godot`을 열고 실행합니다. 처음 쓰는 이름이면 서버가 계정을 만듭니다.
WASD 이동, Enter 채팅, F2 자동 순회(존 1→2→4→3), 마우스 휠 확대/축소입니다.

창 여러 개를 자동으로 돌릴 수도 있습니다(화면 없이 돌리려면 `--headless`를 앞에 붙입니다).

```bat
godot --path Client -- --name=bot1 --auto --tour --quit-after=20
godot --path Client -- --name=bot2 --auto --quit-after=20
```

끝날 때 `[client] 요약 zones=1>2>4>3>1 handoffs=4 othersSeen=1 chats=1 rttMs=7.5 serverConfirmed=true`처럼
한 줄을 남깁니다. 캐릭터는 직접 만든 도형 캐릭터 8종이고, 세션 id로 골라 모든 창에서 같은 사람은 같은 모습입니다.

---

## 검증과 측정

서버에는 단위 테스트가 없습니다. 바이너리 프로토콜이라 패킷 왕복을 손으로 확인하는 REPL 클라이언트와,
최대 1,500세션으로 정확성과 처리량을 잰 부하 도구를 따로 만들어 검증했습니다.

- DB 경로: 우편 5만 건을 보내 **유실 0, 불일치 0**
- 이동 통지: 100명이 10분 동안 움직여 **도달률 1.0**
- **IOCP 교체 뒤 회귀 확인**: 같은 부하 도구로 1,000세션 × 우편 50왕복을 3회 돌려 **불일치 0, 멈춤 0**.
  처리량은 초당 4,767~6,688왕복으로, 교체 전 빌드(초당 5,941왕복)와 같은 범위입니다. 서버 로그에 경고·오류 0
- 테스트 클라이언트 2개로 존 1→2→4→3 순회: 핸드오프 9회, 서로 발견, 채팅 수신, 서버 확인 좌표 수신
- 레인별 적체와 송신 적체를 주기적으로 로그에 남겨, 포화했을 때 병목 지점을 짚을 수
  있게 했습니다. 실제로 이 로그로 "이동 통지가 존 전원에게 나가 인원의 제곱으로 늘어난다"는
  병목을 찾았고, 시야 범위(AOI)로 줄이는 것이 다음 단계입니다.

위 두 항목(우편 5만 건, 100명 10분)은 네트워크 교체 전에 잰 값이고, 교체 뒤에는 1,000세션 회귀로 다시 확인했습니다.

---

## 알고 있는 한계

물어보시면 설명드릴 수 있습니다.

- **인증이 단순합니다.** 비밀번호만 확인하고, 없는 계정은 그 자리에서 만듭니다. 세션 토큰과
  중복 로그인 차단이 없습니다.
- **Gateway를 여러 대 띄울 수 없습니다.** 세션 id가 프로세스마다 1부터 시작해 라우팅 키가
  겹칩니다.
- **큐에 상한이 없습니다.** 과부하가 오래 이어지면 메모리가 계속 늘어납니다. 세션 송신 큐도 같습니다.
- **송신마다 워커로 일을 하나씩 넘깁니다.** 다른 스레드에서 보낸 프레임마다 힙 할당 하나와
  `PostQueuedCompletionStatus` 하나가 듭니다. 브로드캐스트가 많아지면 세션별로 모아 한 번에 넘기거나
  `WSASend` 하나에 여러 버퍼를 싣는 것이 다음 단계입니다(측정 전이라 효과는 추측입니다).
- **DB 쓰기는 메모리를 권위로 봅니다.** World 캐시에 먼저 반영하고 DB에 씁니다. 연결 끊김·교착·타임아웃은
  세 번까지 다시 시도하지만, 그래도 실패하면 되돌리지 않고 Error 로그만 남깁니다. 그 경우 다음 로그인 때
  DB의 옛 값이 실립니다.
- **Windows 전용입니다.** 네트워크가 IOCP이고, 빌드가 `.vcxproj`이며, 비밀번호 해시가 Windows CNG(`bcrypt.h`)를
  씁니다. 네트워크는 `Server/Core/Src/Network` 안에 갇혀 있어 Linux로 옮기려면 이 폴더를 epoll로 다시 쓰면 됩니다.
- **우편함 페이징이 없습니다.** 존에 들어갈 때 우편을 패킷 하나(8KB)에 담을 만큼만 최신순으로
  싣습니다. 존은 받은 우편만으로 우편함을 만들기 때문에, 긴 우편이 많으면 잘린 우편이 그 존의
  통 수 상한과 만료 처리에서 빠집니다.
- **서버 간 링크를 다시 잇지 않습니다.** Gateway↔World, Zone↔World 링크는 기동 때 한 번 연결합니다.
  Gateway 링크가 끊기면 World가 그 Gateway의 접속자를 모두 접속 종료로 정리하지만, Zone 링크가 끊기면
  그 존은 서비스에서 빠지고 그 존에 있던 사람은 다시 접속해야 합니다. 프로세스를 다시 띄워야 복구됩니다.
- **이동 검증이 최소한입니다.** 좌표가 유한한지와 요청 한 번의 거리(존 한 변, 100)만 봅니다. 시간 기반
  속도 검사는 없습니다.
- **서버 간 링크에 인증이 없습니다.** Gateway·Zone이 World에 붙는 포트는 인증 없이 받으므로,
  기본값으로 루프백에만 열어 둡니다. 서버를 여러 대로 나누려면 링크 핸드셰이크 인증이 먼저
  필요합니다.

### 알려진 경합 하나

| 경합 | 결과 | 고치는 방향 |
|---|---|---|
| 우편 추가 직후 같은 우편의 만료 | 추가는 BASIC 레인, 만료는 TICK 레인에서 보고되어 World가 삭제를 먼저 받으면 거절합니다. 다음 입장 때 다시 실려 와 만료되며 맞춰집니다(일시적) | 변경과 보고를 같은 직렬화 경계 안에 두거나, 플레이어별 순번으로 World에서 순서를 복원 |

---

## 라이선스

학습과 포트폴리오 용도입니다.
