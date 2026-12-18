# game-servers

C++23과 Windows IOCP로 만든 **분산 게임 서버**입니다. 서버에는 외부 라이브러리가 없습니다(표준 C++ + Windows API, 테스트만 gtest).

MMORPG 서버를 프로세스 세 종류(Gateway / World / Zone)로 단순화하고, 한 가지 질문에 집중했습니다.

> **게임 상태를 락 없이, 그러면서도 멀티스레드로 처리하려면 어떻게 나눠야 하는가?**

답은 "락을 없앤다"가 아니라 **"락이 필요한 자리를 세어서 줄인다"** 입니다. 데이터마다 누가 만지는지를 따져 세 가지 방법 중 하나를 골랐습니다.

| 방법 | 쓰는 자리 | 예 |
|---|---|---|
| ① 레인 어피니티 | 주인이 분명한 데이터 | 플레이어의 지갑·가방, 세션의 소켓 상태 |
| ② 스냅샷 전달 | 다른 레인이 읽어야 하는 것 | 틱이 도는 유닛 목록, 옆 존에 보내는 고스트 |
| ③ 명시적 락(`RwLocked`) | 주인을 가로질러 읽는 자리 | 유닛 컴포넌트(이동·전투), World의 접속자 표 |

## 📘 설계·문제 해결 문서 → [RockQoo.github.io/game-servers/Docs](https://RockQoo.github.io/game-servers/Docs/)

구조와 원리, 문제 해결 사례는 **그림 위주로 문서 사이트에** 정리했습니다. 이 README는 요약과 빌드·실행 방법만 둡니다.

| 탭 | 내용 |
|---|---|
| [서버 구조](https://RockQoo.github.io/game-servers/Docs/#arch) | 프로세스 역할, 존 배치와 존 이동, 로그인 흐름, 변경이 DB에 닿는 길, 채널, KeepAlive, Core 모듈 |
| [스레드 구조](https://RockQoo.github.io/game-servers/Docs/#thread) | ownerId → 레인, Zone·World 레인, IOCP 세션 어피니티와 송신 묶기, 존 틱 단계, WorkerPool, 칸별 잠금, 종료 순서 |
| [패킷](https://RockQoo.github.io/game-servers/Docs/#packet) | 프레임, 서버 사이 봉투, Gateway 별 묶음, yml → C++·C# 코드 생성 |
| [핵심 기능](https://RockQoo.github.io/game-servers/Docs/#feature) | 기능 표, 시야 Near/Far, 고스트(경계 너머 보이기), 전투 두 단계, 이동 검증, UnitOfWork, 두 단계 퇴장, [NPC 상점·물약·MP](https://RockQoo.github.io/game-servers/Docs/npc-shop.html) |
| [문제 해결](https://RockQoo.github.io/game-servers/Docs/#fix) | 성능 5건(예: 빈 Zone CPU 74% → 3.4%, World CPU 41% → 19%), 버그·동시성 10건 |

| | |
|---|---|
| **언어 / 빌드** | C++23(`/std:c++23preview`), MSVC v145, x64 전용, `.vcxproj` |
| **규모** | C++ 소스 280개(생성 코드 포함) + 테스트 55개. 정적 라이브러리 2(Core, Common) + 서버 실행 파일 4(Gateway, World, Zone, BotServer) + 테스트 실행 파일 13 |
| **외부 의존성** | 서버 없음. 네트워크는 IOCP 직접 구현, DB는 SQL Server(ODBC). 테스트만 gtest(vcpkg) |
| **함께 넣은 것** | DB 스키마·저장 프로시저(`Src/Server/Sql/`), 서버 확인용 Godot 클라이언트(`Src/Client/`), 부하 봇(`Tools/StressBot/`), 서버·클라이언트 공용 정의 코드 생성기(`Shared/Schema/` → `Tools/CodeGen/`) |

---

## 전체 구조

![Gateway → World → Zone 구조](Docs/img/architecture.svg)

맵은 3×2 존(한 변 400)이고, Zone 프로세스 세 개가 존을 둘씩 맡습니다. 존 경계를 넘는 이동은 **재접속 없이** 넘어갑니다.
마을(존 1)이 입장 존이고 몬스터는 구석 훈련장의 허수아비(죽지 않음, 그 안의 플레이어도 쓰러지지 않음)뿐입니다. 나머지 다섯은 작은 무리가 고르게 선 사냥터이고, 부하용 밀도는 `zone.cfg` `spawn.scale`로 켭니다([맵 배치](https://RockQoo.github.io/game-servers/Docs/zone-layout.html)).

```
 y:[400,800)   2 고블린 목책   1 마을       3 오크 진영     ZoneServer.exe 1,2 / 3,6 / 4,5
 y:[0,400)     4 언데드 묘지   5 학살 숲    6 골렘 바위     (묶음 = zones.csv server 열)
               x:[0,400)       x:[400,800)  x:[800,1200)
```

## 핵심 기술

자세한 그림과 설명은 [문서 사이트](https://RockQoo.github.io/game-servers/Docs/)에 있습니다.

1. **모든 일은 주인(`ownerId`)을 갖는다.** 같은 주인의 메시지는 항상 같은 레인(스레드 하나 + 큐 하나)으로 가서 순서대로, 락 없이 처리됩니다.
2. **존은 레인 다섯 개로 나눈다.** LB → BASIC(요청 검사) → TICK(50ms 확정, 유닛은 WorkerPool 병렬) → BROADCAST(틱 끝 통지) + TIMER. 대가는 편중(노는 레인이 바쁜 레인을 돕지 못함)입니다.
3. **I/O 스레드마다 완료 포트 하나.** 세션은 워커 하나에 묶여 버퍼·닫힘 상태에 락이 없고, 송신은 누구나 쌓고 워커가 한 번에 보냅니다.
4. **변경은 UnitOfWork로 기록하고 실패하면 역순으로 되돌린다.** UnitOfWork 하나 = DB 트랜잭션 하나.
5. **id는 서버가 정한다(`RUID`, Snowflake 방식 64비트).** 메모리에서 먼저 확정하고 응답한 뒤 DB에 씁니다.
6. **떠나는 순간의 순서를 지킨다.** 콘텐츠 잠금, 두 단계 퇴장, 로그인 확정 순간의 작은 잠금.
7. **시야 Near/Far.** 5x5를 보면서 받는 사람은 ×0.57.
8. **고스트.** 경계 띠 안의 유닛을 World 경유로 옆 존에 복제, 경계 너머도 때림.
9. **채널.** Zone 프로세스 하나 = 채널 하나, 몰린 존을 나눔.

## 코드 읽는 순서

| 순서 | 파일 | 볼 것 |
|---|---|---|
| 1 | [IoWorker.cpp](Src/Server/Core/Src/Network/IoWorker.cpp), [Session.cpp](Src/Server/Core/Src/Network/Session.cpp) | 워커마다 완료 포트 하나, 세션 어피니티, 송신 묶기 |
| 2 | [Pipeline/Types.h](Src/Server/Core/Src/Pipeline/Types.h) (`LaneIndexOf`), [LaneSet.h](Src/Server/Core/Src/Pipeline/LaneSet.h) | `ownerId` → 레인 배정 |
| 3 | [Task/UnitOfWork.h](Src/Server/Core/Src/Task/UnitOfWork.h), [MailModel.cpp](Src/Server/ZoneServer/Src/Player/MailModel.cpp) | 변경 기록과 역순 롤백, 모델이 Task를 남기는 방식 |
| 4 | [UnitContainer.cpp](Src/Server/ZoneServer/Src/Unit/UnitContainer.cpp), [Unit.h](Src/Server/ZoneServer/Src/Unit/Unit.h), [PlayerContents.cpp](Src/Server/ZoneServer/Src/Player/PlayerContents.cpp) | 병렬 틱, 컴포넌트 칸, 플레이어 모델 칸과 콘텐츠 파일 |
| 5 | [Zone.cpp](Src/Server/ZoneServer/Src/Zone/Zone.cpp) (`Tick`, `UpdateAoi`), [AoiGrid.cpp](Src/Server/ZoneServer/Src/Zone/AoiGrid.cpp) | 존 틱 단계, 시야 Near/Far, 고스트 |
| 6 | [CombatResolver.cpp](Src/Server/ZoneServer/Src/Zone/CombatResolver.cpp) | 전투 2단계 |
| 7 | [WorldServer BasicProcessor.cpp](Src/Server/WorldServer/Src/Processor/BasicProcessor.cpp), [ZoneRegistry.cpp](Src/Server/WorldServer/Src/World/ZoneRegistry.cpp) | 존 이동 결정, 채널, 고스트·묶음 중계 |
| 8 | [DbProcessor.cpp](Src/Server/WorldServer/Src/Processor/DbProcessor.cpp) | 저장 프로시저 호출을 트랜잭션 하나로 실행하는 DB 레인 |

설계 근거(버린 대안, 측정 결과)는 소스 주석에 "왜"로 남겨 두었습니다.

## 코드 규칙 — 불변 규칙 세 개

소스 주석의 "불변 규칙 1·2·3"은 이것을 가리킵니다.

1. **`Src/Server/Core`는 콘텐츠를 모른다.** 게임을 아는 타입·분기·상수는 `Src/Server/Common`이나 각 서버에 둡니다.
2. **모델 메모리에 적용한 변경은 반드시 UnitOfWork에 Task로 남긴다.** Task 목록이 곧 "실제로 적용된 변경"이라,
   빠뜨리면 실패했을 때 되돌릴 수 없고 클라이언트가 서버와 다른 상태로 남습니다.
3. **사람에 묶인 일의 주인은 로그인 전에는 `clientSessionId`, 로그인 뒤에는 `playerId`다.**
   World와 Zone이 같은 값을 써야, 서버를 건너가는 메시지가 받는 쪽에서도 같은 레인으로 갑니다.

## 폴더 구성

| 폴더 | 내용 |
|---|---|
| `Src/Server/Core` | 게임을 모르는 정적 라이브러리. 테스트 `Src/Server/Core/Tests/` |
| `Src/Server/Common` | 서버들이 공유하는 계약: 패킷, id, 에러 코드, 콘텐츠 상한. 생성물은 `Gen/`(손으로 고치지 않음) |
| `Src/Server/GatewayServer`, `WorldServer`, `ZoneServer` | 서버 실행 파일 세 개와 각자의 `Tests/` |
| `Src/Server/BotServer` | 오프라인 모드·개발 봇을 돌리는 봇 서버(World 9300 에 붙고, 봇마다 Gateway 접속 하나). [오프라인 모드](https://RockQoo.github.io/game-servers/Docs/offline-mode.html) |
| `Src/Server/Sql` | 게임 DB 테이블·저장 프로시저, 시드, 준비 스크립트. 설계는 [Src/Server/Sql/README.md](Src/Server/Sql/README.md) |
| `Src/Server/Config` | 서버 설정(스레드 수, 포트, 틱 주기, 시야, 고스트 등) |
| `Src/Client` | 서버 확인용 Godot 4.7(.NET) 클라이언트 |
| `Shared/Schema` | 서버(C++)·클라이언트·봇(C#)이 같이 쓰는 패킷·enum·상수·데이터 테이블 선언 원본 yml |
| `Shared/Data` | 데이터 테이블 csv(존·몬스터·스폰·직업·기술·레벨·아이템·NPC·상점 품목). 서버와 클라이언트·봇이 같은 파일을 읽음 |
| `Scripts` | 서버 실행·종료, 부하 측정(`perf.ps1`), 코드 생성(`codegen.ps1`), QA(`qa.ps1`), 잠금 모양 검사(`check-locks.mjs`) |
| `Tools/StressBot` · `Tools/CodeGen` · `Tools/ClientTests` | 부하 봇 · yml → C++·C# 생성기 · 클라이언트 공용 코드 테스트 |
| `Docs` | 문서 사이트 원본(HTML). [웹에서 보기](https://RockQoo.github.io/game-servers/Docs/) |

---

## 빌드와 테스트

**Visual Studio 2026**("C++를 사용한 데스크톱 개발", MSVC v145)에서 `Src/Server/Server.slnx`를 열고 빌드합니다. 경고 0으로 빌드됩니다.

```bat
MSBuild.exe Src\Server\Server.slnx -p:Configuration=Release -p:Platform=x64 -m
```

산출물은 `.out\bin\x64\Release`에 생깁니다. 같은 빌드가 테스트 실행 파일 13개(Core 모듈 10개 + `GatewayTests`, `WorldTests`, `ZoneTests`)를 만듭니다.
gtest는 VS에 들어 있는 vcpkg가 받습니다. `DbTests`·`WorldTests`는 로컬 DB에 붙고, 못 붙으면 SKIPPED로 넘어갑니다.

빌드부터 잠금 모양 검사, 테스트 13개, 클라이언트·부하 봇 빌드, 클라이언트 테스트, 생성 코드가 yml 과 같은지 검사까지 한 번에(**.NET SDK**, **Node.js** 필요):

```bat
powershell -ExecutionPolicy Bypass -File Scripts\qa.ps1
```

## 실행

필요한 것: **SQL Server**(`127.0.0.1,1433`), **ODBC Driver 17 for SQL Server**, `sqlcmd`.

**1. DB 준비** — DB·로그인을 만들고 스키마와 시드를 넣습니다. 다시 돌려도 됩니다.

```bat
powershell -ExecutionPolicy Bypass -File Src\Server\Sql\setup-db.ps1
```

관리자 접속은 기본이 Windows 인증입니다. sa로 붙으려면 `-SaPassword <비밀번호>`, 다른 서버면 `-Server <주소>`를 줍니다.

**2. 서버 실행** — 서버 6개가 각자 콘솔 창으로 뜹니다(World → Zone 1,2 → Zone 3,6 → Zone 4,5 → Gateway → BotServer 순, 묶음은 `Shared/Data/zones.csv`의 `server` 열). 채널을 늘리려면 `-Channels N`, 개발 봇을 띄우려면 `-DevBots N`.

```bat
powershell -ExecutionPolicy Bypass -File Scripts\start-servers.ps1
```

끌 때는 각 창에서 **Ctrl+C** 또는 창 닫기(큐를 비우고 DB 쓰기를 마친 뒤 끝납니다. 창 닫기는 OS 가 기다려 주는 시간 안에서 최대 4초까지만 기다립니다). `Scripts\stop-servers.ps1`은 한꺼번에 강제로 내립니다.
포트는 클라이언트 9000, Gateway→World 9100, Zone→World 9200, BotServer→World 9300입니다. World의 내부 포트는 기본으로 `127.0.0.1`에만 열립니다.
서버·부하 봇·클라이언트를 한 번에 띄우는 데모는 `Scripts\demo.ps1`(`-Bots 50 -Minutes 15 -Name rockqoo`)입니다.
오프라인 모드 데모는 `Scripts\demo-offline.ps1`(`-DevBots 4`, `-Headless`)입니다. 클라이언트 두 개가 뜨고, 한쪽이 경로를 찍고 오프라인을 시작하면 다른 쪽에 봇이 보입니다.

> 소스와 준비 스크립트의 DB 계정(`game_db` / `0000`)은 **로컬 개발용 기본값**입니다. WorldServer는 환경 변수
> `GAME_SERVERS_DB_CONN`이 있으면 그 연결 문자열을 씁니다.

## 테스트 클라이언트와 부하 봇

`Src/Client/`는 서버가 실제로 도는지 눈으로 확인하는 **검증 도구**입니다(Godot 4.7 .NET, C#).
WASD 이동, 1·2·3·4 직업 기술, 5 HP 물약, 6 MP 물약, 상점 주인 클릭 = 상점 창(사기·팔기), I 가방(물약 칸 클릭 = 먹기), M 우편, Enter 채팅, F2 자동 순회, F3 시야 격자, F4 전투 표시, P PvP,
F5 오프라인 경로 지점(Shift+F5 지우기), F6 오프라인 시작, F7 봇 행동 트리 패널.

```bat
godot --headless --path Src/Client -- --name=bot1 --auto --tour --quit-after=20
```

`Tools/StressBot`은 수백 연결로 이동·전투·룻 줍기를 하는 부하 봇입니다. 자기 이동 요청에 대한 응답이 3초 넘게 안 오면 `STALL`로 세고,
끝에 받은 골드·아이템 합을 `check-db.ps1`의 DB 합과 비교합니다. 측정 모드(`--mode=gather|handoff|login`)와
`Scripts/perf.ps1`은 [부하 측정 지표](https://RockQoo.github.io/game-servers/Docs/perf-metrics.html)에 정리했습니다.
봇은 사냥할 몬스터가 없는 마을에서 시작하므로, 사냥 부하는 `--home-zone=5 --cross=0`(학살 숲 안만 돈다)으로 겁니다. `--cross=0`을 빼면 봇은 목표를 고를 때마다 `--cross`(기본 0.2) 확률로 월드 아무 지점을 골라 학살 숲 밖으로 나갑니다.

```bat
dotnet run -c Release --project Tools/StressBot -- --bots=200 --duration=300 --home-zone=5 --cross=0
```

---

## 알고 있는 한계

물어보시면 설명드릴 수 있습니다.

- **인증이 단순합니다.** 비밀번호만 확인하고, 없는 계정은 그 자리에서 만듭니다. 세션 토큰이 없습니다. 같은 계정으로 다시 로그인하면 앞 접속을 끊고, 그 퇴장이 끝날 때까지 306으로 거절합니다(클라이언트·봇은 0.5초 뒤 자동 재시도).
- **Gateway를 여러 대 띄울 수 없습니다.** 세션 id가 프로세스마다 1부터 시작해 라우팅 키가 겹칩니다.
- **큐에 상한이 없습니다.** 과부하가 오래 이어지면 메모리가 계속 늘어납니다. 세션 송신 버퍼도 같습니다(역압 미구현).
- **DB 쓰기는 메모리를 권위로 봅니다.** World 캐시에 먼저 반영하고 DB에 씁니다. 연결 끊김·교착·타임아웃은 세 번까지 다시 시도하지만, 그래도 실패하면 Error 로그만 남깁니다.
- **Windows 전용입니다.** 네트워크가 IOCP이고 비밀번호 해시가 Windows CNG를 씁니다. 네트워크는 `Src/Server/Core/Src/Network` 안에 갇혀 있어 Linux로 옮기려면 이 폴더를 epoll로 다시 쓰면 됩니다.
- **우편함 페이징이 없습니다.** 존에 들어갈 때 우편을 패킷 하나(1MB)에 담을 만큼만 최신순으로 싣습니다.
- **서버 간 링크에 인증이 없고, Gateway·Zone 링크는 다시 잇지 않습니다.** Gateway·Zone은 기동 때 한 번 연결합니다. BotServer만 World 링크가 끊기면 1초마다 다시 붙습니다. World의 내부 포트(9100·9200·9300)는 루프백에만 엽니다. 9300에는 오프라인 토큰이 오가므로, 같은 PC의 프로세스가 BotServer보다 먼저 붙으면 그 연결이 BotServer 링크가 됩니다(살아 있는 링크가 있으면 새 연결은 닫습니다). 공유 비밀로 링크를 확인하는 일은 다음 단계입니다.
- **이동 검증은 존 서버가 받은 시각 기준입니다.** 패킷에 클라이언트 시각이 없어 지연으로 몰려 온 이동은 예산 상한(1초치)까지만 받아 줍니다. 존 이동이 1.2초보다 오래 걸리면 새 존의 첫 이동이 한 번 보정됩니다. 여유(1.2배) 안의 빠르기는 통과하고, 거절이 쌓여도 로그만 남기고 끊지 않습니다. 존 이동 중 떠나는 존이 보낸 보정은 새 존에서 보정이 한 번 더 날 수 있지만 고리에 갇히지는 않습니다(`MoveRequestTest.CorrectionFromTheZoneBeingLeftSettlesInTheNewZoneWithAtMostOneMoreCorrection`).
- **몬스터는 아직 경계 너머를 때리지 않습니다.** 플레이어는 경계 너머 고스트를 때릴 수 있지만(원래 존이 판정), 몬스터 → 경계 너머 플레이어(보스 광역 포함)는 다음 단계입니다.
- **HP는 존을 옮기면 다시 찹니다.** 전투 상태를 핸드오프에 싣지 않습니다.
- **재접속 유예가 없습니다.** 연결이 끊기면(시간 초과 포함) World가 바로 퇴장을 시작합니다.
- **로그인하지 않고 ping 만 보내는 연결은 끊지 않습니다.** 직업 고르기 화면에 사람이 머무는 것과 구별하지 않습니다.

### 알려진 경합 하나

| 경합 | 결과 | 고치는 방향 |
|---|---|---|
| 우편 추가 직후 같은 우편의 만료 | 추가는 BASIC 레인, 만료는 TICK 레인에서 보고되어 World가 삭제를 먼저 받으면 거절합니다. 다음 입장 때 다시 실려 와 만료되며 맞춰집니다(일시적) | 변경과 보고를 같은 직렬화 경계 안에 두거나, 플레이어별 순번으로 World에서 순서를 복원 |

## 라이선스

학습과 포트폴리오 용도입니다.
