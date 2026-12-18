# game-servers (면접 제출본)

C++23 / Windows IOCP 분산 게임 서버(Gateway → World → Zone). **면접용 포트폴리오로 서버에 집중한 저장소**다.
2026-12-03 `Projects/asio-server`(044496b)의 커밋된 파일을 `.git` 없이 가져와 새로 시작했고,
같은 날 asio를 걷어내고 네트워크를 IOCP로 직접 구현했다. `asio-server`는 그대로 두고 더 고치지 않는다.

## 무엇을 남겼나

| 경로 | 내용 |
|---|---|
| `Src/Server/` | Core(정적 라이브러리), Common(공유 계약), Gateway/World/Zone 서버, 솔루션 `Server.slnx` |
| `Src/Server/Sql/` | 게임 DB(`game_db`) 스키마와 SP |
| `Src/Server/Config/` | 서버 설정(빌드 후 실행 파일 옆 `config/`로 복사) |
| `Shared/Data/` | 데이터 테이블 CSV(`zones.csv`·`monsters.csv`·`spawns.csv`·`classes.csv`·`skills.csv`·`levels.csv`·`props.csv`·`items.csv`·`npcs.csv`·`npc_shop_items.csv`·`training_areas.csv`). `spawns.csv`·`props.csv`·`npcs.csv`·`npc_shop_items.csv`·`training_areas.csv`는 `Tools/ZoneLayout/build-layout.mjs`가 만든다(손으로 고치지 않는다). 서버(빌드가 `.out/bin/.../data/`로 복사)와 클라이언트·StressBot이 **같은 파일**을 읽는다 |
| `Scripts/` | 서버 6개 실행·종료(`start-servers.ps1`, `stop-servers.ps1`, Zone 묶음은 `zone-servers.ps1`이 `zones.csv` `server` 열로 정함), 데모(`demo.ps1` = 서버 + 부하 봇 창 + Godot 클라이언트 창, 서버는 남김, `demo-offline.ps1` = 오프라인 모드), 부하 측정 결과 모으기(`perf.ps1`), QA(`qa.ps1`), CodeGen 실행·커밋 비교(`codegen.ps1`, `check-gen-committed.ps1`), 잠금 검사(`check-locks.mjs`), 문법 검사(`check-style.ps1`) |
| `Src/Client/` | 서버 확인용 Godot 4.7 .NET 클라이언트(C#). 로그인·이동·존 이동·시야 안 플레이어·몬스터(경계 너머 고스트 포함)·전투·룻 줍기·채팅. `-- --sandbox`는 서버 없이 전투 손맛을 맞추는 화면(`Scripts/Sandbox/`, 판정은 가짜 서버 `SandboxJudge` 한 곳, `--sandbox-demo` 자동 시연, Tab 기사·마법사 전환, `--class=mage` 마법사부터 시작, 2026-12-13). 게임 화면의 타격감 연출은 `Game/HitFeel.cs`(서버 결과가 온 뒤 불꽃·번쩍임, 내가 때리거나 맞으면 히트스톱·화면 흔들림, H·J 끄기). 내 공격은 예측한다(`Game/AttackPrediction.cs`: 보내는 즉시 내 동작, 서버 결과가 오면 다시 틀지 않음, 거절되면 동작을 끊음, 시전 기술은 제외). `--lag-ms=N`은 받은 패킷을 N ms 늦게 처리해 먼 서버를 흉내 낸다(요약 `predicted·confirmed·rolledBack·predictLeadMs`) |
| `Tools/StressBot/` | 부하 봇(.NET 콘솔). 클라이언트 `Protocol.cs`·`PacketFrame.cs`·`GameLink.cs`를 링크해 쓴다. `check-db.ps1`로 DB 합계 확인 |
| `Tools/ClientTests/` | 클라이언트·봇 공용 코드(`Src/Client/Scripts/Net`, 소스 링크)의 핵심 테스트(생성 패킷 바이트와 CodeGen·GameData 스냅샷만, MSTest, NuGet 패키지 2개라 처음엔 네트워크 필요). `dotnet test Tools/ClientTests`, QA가 돌린다 |
| `Shared/Schema/` | 서버(C++)·클라이언트·봇(C#)이 같이 쓰는 정의의 원본 yml(쓰임별 파일 하나에 enum·const: `packet`·`error`·`task`·`item`·`character`·`combat`·`move`·`limit`·`aoi`·`npc`.yml, 패킷·구조체는 링크별 `ids`·`info`·`client-zone`·`client-world`·`gateway-world`·`world-zone`.yml, 데이터 테이블은 `game-data`.yml(그 열거형 `monster`.yml). 생성 결과는 `Src/Server/Common/Gen/`·`Src/Client/Scripts/Net/Gen/`, 패킷 바이트 테스트는 `Src/Server/ZoneServer/Tests/Gen/`·`Tools/ClientTests/Gen/`, 데이터 테이블 서버 쪽은 `Src/Server/ZoneServer/Src/Data/Gen/` |
| `Tools/CodeGen/` | `Shared/Schema/*.yml` → 생성 코드(.NET 콘솔, YamlDotNet). 실행 `Scripts/codegen.ps1`(`-Check` 비교만, `-SelfTest` 검사기 시험 `SelfTest/`의 yml 하나 또는 yml 여러 개 든 폴더 하나 = 사례, 첫 줄들 `# expect: 파일:줄: 문구`·`# expect-output:`). 이름·값 중복, 밑 타입 범위(정수 식은 생성기가 계산해 중간·결과 범위까지 보고 그 값을 리터럴로 내며 식은 주석으로만 남긴다, 앞자리 0 금지), float 식 모양(`{float 상수}`·`1.5f`·`+ - * / ( )`만), 상수 이름 중복, 예약값, 대역, C++/C# 예약어·서버 pch(windows.h·C 런타임) 매크로 이름, doc 끝 역슬래시(`\`), 패킷(이름·id 중복, 모르는 타입, 목록·문자열 상한 1~65535, 상한대로 채운 본문이 한 프레임에 드는가, C# 쪽이 C++ 전용 타입을 쓰는가), 태스크 본문(`task.yml` 값의 `payload`가 모르는 구조체·패킷, 값 0(None) 말고 빠짐, None 에 있음, 밑 타입 uint16 아님, C# 이 csConsts 아님·payload 구조체가 C# 에 없음, C# 읽기 함수 이름이 상수와 겹침), 데이터 테이블(표·csv·열 이름 중복, 모르는 타입·열거자·상수, 범위가 타입 밖·min > max, default·empty 값, 키 열 없음·키 타입, C# 표의 키, ref 대상 표 없음·키 타입 다름, with 짝, 표는 yml 하나에만)을 검사하고 틀리면 파일:줄로 멈춘다 |
| `Docs/` | 문제 해결 기록(HTML, 한글 목차 `index.html`). 증상 → 진단(덤프) → 이전·개선 구조 → 결과 |
| `Src/Server/Core/Tests/` | Core 모듈별 gtest 실행 파일(`<모듈>Tests`), 공통 설정 `CoreTests.props` |
| `Src/Server/*/Tests/`, `Src/Server/Tests/` | 서버 테스트(`GatewayTests`, `WorldTests`, `ZoneTests`), 공통 설정 `Src/Server/Tests/ServerTests.props` |
| `.out/` | 빌드 산출물 전부(커밋 안 함). `bin/x64/<구성>/`(서버·테스트 exe, 로그, data·config 복사본), `obj/<프로젝트>/`(C++ 중간 파일), `vcpkg_installed/`, .NET 도구 `bin/<프로젝트>/`·`obj/<프로젝트>/`. Godot 클라이언트 빌드만 Godot 방식대로 `Src/Client/.godot/` |
| `vcpkg.json` | 테스트용 gtest만(manifest 모드). 서버 실행 파일은 쓰지 않는다 |
| `Directory.Build.props` | `$(RepoRoot)`, `$(SrcRoot)`(C++ include 기준 `Src\` -- `#include "Server/Common/..."`), `$(OutRoot)`(`.out\`) 정의와 .NET 도구 artifacts 출력. 없으면 include·출력 경로가 깨진다 |
| `README.md` | 요약(핵심 질문·세 가지 방법·핵심 기술 한 줄씩)과 빌드·실행·코드 읽는 순서·코드 규칙·한계만 둔다. 구조·원리·문제 해결은 문서 사이트(GitHub Pages `https://RockQoo.github.io/game-servers/Docs/`, 원본 `Docs/index.html`, 2026-12-08 사용자 결정)에 그림 위주로 두고 README 는 링크한다. 구조나 기능이 바뀌면 둘 다 고친다. 소스 주석이 README 절("알고 있는 한계"·"핵심 기술" 1·2·"빌드"·"실행"·"코드 규칙")을 가리키므로 그 절 이름은 유지한다 |

서버에는 외부 라이브러리가 없다(표준 C++ + Windows API). 테스트만 gtest를 vcpkg로 받는다(2026-12-03). 운영툴(GmTool)과 asio::strand 레인 백엔드는 2026-12-03 사용자 결정으로 뺐다.

## 규칙

- 소스 주석의 "불변 규칙 1·2·3"은 README의 "코드 규칙" 절이다. 다른 판단보다 우선한다.
- 주석·문서는 한국어. 소스는 UTF-8(BOM 없음), 저장소는 LF·작업 사본은 CRLF(`.gitattributes`).
- **주석은 코드에 드러나지 않는 "왜"만 쓴다**(2026-12-08 사용자 결정, 주석이 많아 읽기 어려움). 무엇을 하는지는 이름과 코드가 말한다.
  - 남기는 것: ① 이유 -- 순서·방식을 바꾸면 버그가 나는 곳(`// 인증 플래그보다 먼저 쓴다: 플래그를 본 TIMER 가 새 시각도 보게`) ② 전제·불변 조건 -- 부르는 쪽이 지켜야 하는 것(`// 전제: playerId 하나에 접속 하나(World 가 보장)`) ③ 함정 -- 모르고 고치면 깨지는 것(`// near·far 는 windows.h 매크로`).
  - 쓰지 않는 것: 리뷰·날짜 경위("2차 리뷰 C1-02", "2026-12-08" → 커밋 메시지), 코드를 말로 다시 쓴 설명, 여러 곳에 되풀이한 설명(한 곳 + `// 자세히: Docs/<문서>.html`), 테스트가 지키는 동작의 긴 설명(`// 재현: <테스트 이름>` 한 줄).
  - 길이: 한 자리 1~2줄, 파일·클래스 맨 위 개요 5줄 이내. 더 길면 Docs 로 옮긴다.
  - 이 CLAUDE.md 와 README 는 규칙 문서라 예외(경위·날짜를 적어도 된다).
- **문법은 최대한 타이트하게, 성능과 안전 쪽으로 보수적으로**(2026-12-10 사용자 결정). 새 코드도 고치는 코드도 지킨다.
  - C++: 멤버를 바꾸지 않는 멤버 함수는 `const`. 오른쪽에서 타입이 드러나거나 추론되는 변수는 `auto`(바꾸지 않으면 `const auto`). 바꾸지 않는 지역 변수·값 매개변수는 `const`(잠금 가드 `lock_guard`·`scoped_lock`·`unique_lock`·`shared_lock`은 예외 -- 붙여도 안 붙여도 된다).
    반환값을 버리면 안 되는 함수(`EErrorCode`, `std::expected`, 성공 여부 bool)는 `[[nodiscard]]`. 인자 하나로 부를 수 있는 생성자는 `explicit`. 재정의는 `override`(더 내려가지 않으면 `final`). `noexcept` 함수 안에서 할당하지 않는다(할당하면 `noexcept`를 뗀다).
    스마트 포인터로 들고 다니는 클래스는 안에 별칭을 두고 밖에서는 별칭만 쓴다: `using SPtr = std::shared_ptr<X>;`·`using WPtr = std::weak_ptr<X>;`·`using UPtr = std::unique_ptr<X>;`(쓰는 것만) -> `Player::SPtr`, `BotAgent::UPtr`(2026-12-10 사용자 결정). `std::shared_ptr<Player>`처럼 직접 쓰지 않는다(표준·외부 타입은 예외).
  - C#: 타입이 드러나거나 추론되는 지역 변수는 `var`. 생성자 뒤에 바뀌지 않는 필드는 `readonly`, 상태를 바꾸지 않는 struct 멤버는 `readonly`(전부 그렇다면 `readonly struct`).
    타입 고르기: 작고(대략 16~24바이트 이하) 바뀌지 않는 값을 자주 만들고 버리면 `readonly record struct`(비교가 필요 없으면 `readonly struct`) -- 패킷·좌표·데이터 행.
    정체성·바뀌는 상태·오래 사는 것·큰 것은 `class`, 상속하지 않으면 `sealed class`. `record`(class)는 힙 할당 + 값 비교가 다 필요할 때만(드물다).
    struct 를 `object`·인터페이스 타입으로 넘기면 박싱(힙 할당)이 생긴다 -- 제네릭 제약(`where T : struct, IFoo`)으로 받는다. 큰 `readonly struct`는 `in`으로 넘긴다(`readonly`가 아닌 struct 를 `in`으로 넘기면 방어적 복사).
    함정: `readonly`가 아닌 struct 를 `readonly` 필드에 두면 멤버를 부를 때마다 방어적 복사가 생긴다 -- struct 를 먼저 `readonly`로 바꾸고, 바꿀 수 없으면(값을 바꾸는 버퍼 등) 필드를 `readonly`로 두지 않는다.
  - 검사: `Scripts/check-style.ps1`(C++ = VS 의 clang-tidy + `.clang-tidy`, C# = `dotnet format style` + `.editorconfig`, 결과 `.style/`, 로컬 전용). 평소 빌드에는 붙지 않는다. 기본 QA(`qa.json`)가 `-Strict` 로 돌려 위반이 하나라도 있거나 clang 이 파싱하지 못하는 파일이 있으면 실패한다(2026-12-10 위반 0 정리). 일부러 예외로 둔 곳은 `NOLINT(규칙)` + 이유 주석(예: `LogProxy` 의 nodiscard).
    도구가 못 보는 것: 값 매개변수 `const`, `make_unique` 같은 함수 결과의 `auto`, const 멤버 함수가 아닌 함수의 `[[nodiscard]]`, `noexcept` 안 할당 -- 이것들은 사람이 본다.
    스마트 포인터 별칭은 clang-tidy 규칙이 없어 같은 스크립트가 줄 단위로 본다(규칙 이름 `smart-ptr-alias`): `Src/Server`(Gen 제외)에 class/struct 로 정의한 이름 하나를 `std::shared_ptr<[Ns::]이름>` 꼴로 직접 쓰면 위반이다. const 대상(`std::shared_ptr<const X>`)·커스텀 deleter·표준 타입·템플릿 인자는 별칭이 없어 보지 않는다. 일부러 쓴 줄은 끝에 `// alias-ok: 이유`. 함정: 별칭은 상속된다 -- 파생 클래스를 스마트 포인터로 들면 그 클래스에도 별칭을 따로 둔다(`Monster::SPtr`가 없으면 `Unit::SPtr`가 된다).
- **`Docs/` 문장은 풀어 쓴 평서문이다**(2026-12-08 사용자 결정). 예: "World 서버가 1초 동안 패킷 61,161개를 받아서, 하나하나 Gateway로 다시 보냈다".
  - "누가 무엇을 했다"로 쓴다. "A·B·C" 나열이나 "→" 화살표로 문장을 대신하지 않는다(그림 안 이름표는 괜찮다).
  - 숫자는 그대로 쓴다(6.1만 → 61,161, ×0.57 → "43% 줄었다"). 측정 조건은 본문 문장에서 빼서 따로 적는다.
  - 문제를 적으면 "그래서 무엇이 나빴나"를 이어서 한 문장 쓴다.
  - 프로젝트 안에서 지어낸 말(주인, 봉투, 링크, 찍어 넘김, 같은 길 등)을 쓰지 않는다.
- **문서 용어**(2026-12-08 사용자 결정): 문서마다 **처음 한 번만** 괄호로 코드 이름을 붙이고, 그 뒤는 한글만 쓴다.

  | 문서에서 쓰는 말 | 뜻 / 처음 나올 때 풀이 |
  |---|---|
  | 스레드 큐(Lane) | 스레드 하나 + 대기열 하나 |
  | 패킷(Frame) | 직렬화한 헤더 + 패킷 데이터(Body). 헤더만 말할 때 "패킷 헤더(6바이트)" |
  | 패킷ID(PacketId) | 패킷 종류 번호(이동 요청, 채팅 등). "원래 번호"·"안쪽 번호"라고 쓰지 않는다 |
  | 세션ID, 플레이어ID | `sessionId`(clientSessionId), `playerId`. "봉투"·"주인" 대신 "패킷 앞에 세션ID를 붙인다", "같은 플레이어ID는 같은 스레드 큐로" |
  | 틱 | 50ms마다 도는 갱신 |
  | 시야(AOI) 알림 | 주변 5x5 셀 안 사람에게 보내는 이동·출현·사라짐·전투 알림 |
  | ClientBundle | 같은 Gateway로 가는 시야 알림을 하나로 묶은 패킷 |
  | 셀(Cell) | 시야 격자 한 칸(25 단위) |
  | 스냅샷(Snapshot) | 다른 스레드로 넘기는 그 순간 값의 복사본 |
  | 세션(Session) | 클라이언트 접속 하나 |
  | 서버 연결(Link) | 서버끼리의 TCP 연결 |

  스레드 큐 이름(BASIC·TICK·DB·TIMER 등)은 코드 이름 그대로 두되 문장의 주어로 쓰지 않는다("요청 처리 스레드 큐(BASIC)가 검사한다").
- **`Docs/` 쓰는 모양**(2026-12-11 사용자 결정, 견본 `aoi-tick-locks.html`·`perf-stage2-summary.html`): 긴 문단은 읽기 불편하다. 절마다 **그림 하나 + `- 한 문장` 요점 3~4줄**(차례가 있으면 `1. 2. 3.`). 위 "풀어 쓴 평서문"은 요점 한 줄 한 줄에 적용한다.
  - 숫자는 막대그림으로 보이고 표는 접는 칸에 둔다. 같은 주제의 고친 것 여러 개는 문서를 쪼개지 않고 한 문서 안에서 "1·2·3" 소제목 + 그림 하나씩.
  - 접는 칸(`<details>`)도 요점 + 필요한 곳 그림, 조금 더 자세히(회차 표·측정 조건·효과 없던 이유). 본문 뒤에 "이어서"·"추가" 절을 덧붙이지 않고 틀 안 자리에 넣는다.
- **`Docs/` 문서 틀**(2026-12-08 사용자 결정): 그림 위주, 긴 과정은 맨 아래 `<details>`로 접는다.
  - A. 성능 개선·트러블슈팅: 이슈 → 문제 지점(그림) → 원인 → 구조 전·후(그림) → 핵심 코드 전·후 → 성능 전·후(조건과 함께) → 접어 두기.
  - B. 기능 구현: 무엇이 들어갔나 → 구조 그림 → 흐름 → 핵심 코드 설명 → 설정·데이터 → 접어 두기.
- 경고 0으로 빌드한다: `MSBuild.exe Src\Server\Server.slnx -p:Configuration=Release -p:Platform=x64 -m`
- 테스트: 위 빌드가 `.out\bin\x64\Release\<모듈>Tests.exe` 10개(Base, Sync, Metrics, Task, Packet, Log, Timer, Pipeline, Network, Db)와
  서버 테스트 3개(`GatewayTests`, `WorldTests`, `ZoneTests`)를 같이 만든다(BotServer 는 테스트 실행 파일이 없다, 2026-12-10 정리). GatewayTests 는 금지 패킷 처리만 본다(`C2GHandlerTest`: 금지 패킷이면 끊고 World 로 안 감·종료 통지는 감, 허용·금지 대역 양 끝과 0·65535, 한 수신 조각에서 금지 패킷 뒤에 붙은 허용 패킷과 닫기 전에 온 다음 조각의 허용 패킷은 안 감, 첫 패킷이 금지면 닫고 첫 패킷 대기 표에서 빠짐). DbTests·WorldTests 는 로컬 game_db(`GAME_SERVERS_DB_CONN`)에
  붙고, 못 붙으면 SKIPPED 로 넘어간다. DbTests 는 전역 임시 객체(`##`)만 만들고, WorldTests 는 전용 계정 `wt_mail_buy`·`wt_loot`·`wt_class_mage`·`wt_level`·`wt_shop` 만 쓴다.
  ZoneTests 는 작업 단위 커밋·롤백·우편 구매·시야 격자·존 이동과 고스트·전투 판정·룻과 가방·상점과 물약·레벨·패킷 바이트·생성 스냅샷을 본다(`[AOI]` 줄에 이동 한 번당 받는 사람 수를 존 전체·Near·5x5 전부·Near+Far로 찍는다).
  vcpkg는 VS에 들어 있는 것(`VCcpkg`, `VCPKG_ROOT`가 있으면 그것)을 쓴다. Console은 콘솔 입력에 묶여 테스트하지 않는다.
  새 Core 테스트 실행 파일은 `CoreTests.props`를 import하고 `Server.slnx`의 `/Core.Tests/` 폴더에 넣는다. 서버 콘텐츠 테스트는
  `ServerTests.props`(그 서버의 pch, `$(ServerSrcDir)`)를 import하고 `/Server.Tests/` 폴더에 넣는다.
- **CodeGen**(2026-12-06, 1단계 = enum·const): 서버와 클라이언트가 같이 쓰는 열거형·상수(`PacketId`·`EErrorCode`·`ETaskType`·재화·아이템·직업·전투 enum,
  채팅·가방·전투·시야 칸 상수 등)는 `Shared/Schema/<그룹>.yml`이 원본이고 **yml 파일 하나 = 출력 하나**(C++ `Src/Server/Common/Gen/<그룹>.h`, C# `Src/Client/Scripts/Net/Gen/<그룹>.cs`)로 생성된다. 크기가 아니라 yml 파일 단위로 나누므로, 파일이 커지면 yml 을 나눈다(전투 enum 하나 바꿔도 Gateway 가 다시 컴파일되지 않게).
  **`Gen/` 폴더 파일은 손으로 고치지 않는다**(생성기가 원본에 없는 파일을 지우고 다시 쓴다, 맨 위 "자동 생성" 주석).
  **대상(enum·const·패킷·데이터 테이블)을 추가·수정할 땐 yml 수정 → `Scripts/codegen.ps1` → 그 다음 구현** 순서다. 사람 코드는 Gen 밖에 두고
  사람 헤더(`PacketId.h`→`Gen/Packet.h`, `TaskKind.h`→`Task.h`, `CharacterClass.h`→`Character.h`, `Combat.h`→`Combat.h`, `ContentLimit.h`→`Limit.h`, `AoiGrid.h`→`Aoi.h`)는 필요한 Gen 을 include 하고 도우미·값을 더 둔다.
  include 자리만 지키던 껍데기 헤더(`ErrorCode.h`·`CurrencyType.h`·`CurrencyInfo.h`·`MailInfo.h`·`Packet/ClientPackets.h`·`LoginPackets.h`·`WorldPackets.h`)는 2026-12-11 정리 3-7 에서 지웠다 -- 쓰는 곳은 `Gen/<그룹>.h`(또는 도우미가 있는 `ZonePackets.h`·`ZoneLinkPackets.h`)를 바로 include 한다. 내용 없이 다른 헤더만 include 하는 헤더를 다시 만들지 않는다.
  C# 상수는 기존 클래스(`Packets`·`ClassTable`·`SkillTable`·`ZoneLayout`·`TaskKinds`)의 partial 로 들어가므로 그 손 클래스는 `partial` 이어야 한다.
  C++ 은 `Src/Server/Common/CommonGen.props`(와일드카드 `Gen/**`)로 Common 에 보이고, StressBot·ClientTests 는 `Src/Client/Scripts/Net/Gen/*.cs`를 와일드카드로 링크한다.
  생성 파일은 CRLF·UTF-8(BOM 없음), `.gitattributes`가 eol=crlf 로 고정. QA 가 `--self-test`·`--check`(다시 만든 결과 = 지금 Gen)와 `Scripts/check-gen-committed.ps1`(`Gen`·`Schema`·`Tools/CodeGen`에 `git diff HEAD`·추적 안 된 파일이 없어야 함, 시험 `check-gen-committed-test.ps1`)를 본다. yml·생성기·다시 만든 Gen 을 같이 커밋해야 QA 가 통과한다.
  값이 생성 전과 같은지는 `ZoneTests`의 `CodeGenSnapshotTest`(static_assert, 밑 타입 포함)와 `ClientTests`의 `CodeGenSnapshotTests`가 지킨다. 한쪽만 쓰는 enum·상수는 yml 에 넣지 않는다.
  enum 의 값 수·아는 값·이름을 손으로 따라 쓰지 않는다(2026-12-11 정리 3-6): `cppValues: true` 면 C++ 값 목록 `k<이름>Values`와 `IsKnown(값)`, `cppNames: true` 면 snake_case 이름 표 `k<이름>Names`(`Core::EnumName`, `FindEnum`·`NameOf`)가 같이 나온다. `ETaskType`은 카테고리마다 대역(`range`)이라 대역 밖 값은 codegen 이 멈춘다.
- **CodeGen 2단계 = 패킷**(2026-12-06): 콘텐츠 패킷과 그 안의 구조체·id 타입도 yml 이 원본이다. 링크별 파일: `ids.yml`(StrongId: PlayerId·MailId·ItemId·UnitId·ZoneId·ChannelId·SkillId),
  `info.yml`(MailInfo·CurrencyInfo·ItemInfo·LevelInfo·TaskRecord, 형식 설명은 이 파일 맨 위), `client-zone.yml`, `client-world.yml`, `gateway-world.yml`, `world-zone.yml`(ELeaveReason·고스트 구조체 포함).
  키: `structs`/`packets` 항목마다 `name`·`doc`·`fields`(필드 `name`·`type`·`doc`, 목록 `list<T>`·문자열·`bytes`는 `max`(+`maxName`·`maxDoc` → C++ `k<이름>`, C# `Max<이름>` 상수), 정수·enum `default`),
  `cs`(true = C# 도 같은 이름, 문자열 = C# 이름, 없으면 C++ 만), 패킷 id 는 이름과 같고 `ids`(같은 모양 두 id → C++ template + using, C# 없음), 구조체는 `cppEquality`·`cppValidBy`(id 필드로 `IsValid()`).
  타입: int8~uint64·float·bool·string·bytes·ids.yml 의 id·yml enum·앞서 정의한 구조체(파일 사이 순환 금지). 와이어는 손 코드와 같다(LE, 문자열·목록 uint16 길이, bool 1바이트).
  C++ 은 구조체 + `SERIALIZE_FIELDS` + `kPacketId`, 고정 크기면 생성기가 계산한 `kWireBytes`(`PacketFormatTest`의 손 크기 static_assert 와 맞춘다).
  패킷이 있는 yml 마다 C++ id 분기 `Visit<출력 이름>Packet(id, payload, visitor)`(생성 switch, visitor 는 `Core::Overloaded{람다...}`, 받지 않는 패킷은 풀지 않음, 결과 `Core::EPacketVisit` Handled·Malformed·NotHandled -- 로그는 부른 쪽이 고른다, `Core/Src/Packet/PacketVisit.h`)도 나온다. 레인 처리기는 `Core::PacketDispatcher` 등록 그대로이고, 손 switch 를 쓰던 곳(BotServer `BotAgent::OnFrame`·`W2BHandler`, World 봇 링크 `OnRecvBotStream`)이 이것을 쓴다(2026-12-11 정리 3-6).
  사람 헤더(`Ids.h`·`ItemInfo.h`·`LevelInfo.h`·`ZonePackets.h`·`ZoneLinkPackets.h`)는 Gen 을 include 하고 값·도우미(`kStartLevel`·`FitSnapshotMails`·`FilterGhostSyncFor` 등)만 둔다.
  전송 계층 봉투(`RelayEnvelope.h`)는 "남은 전부" 꼬리 때문에 손 코드 그대로다.
  C# 은 client 에 보이는 패킷(`cs` 있는 것)만 `Packets` 안 `readonly partial record struct`(`IPacketData<T>`, `Write(ref PacketWriter)`·`Read(ref PacketReader)`·`ToBytes()`·`TryRead(span, out)`, Span·BinaryPrimitives)로 만든다.
  `PacketWriter`·`PacketReader`와 기존 호출 모양 도우미(`Packets.Move`·`TryReadMoves` 등)는 `Protocol.cs`(사람 코드)에 있다.
  **바이트 테스트**: 패킷·구조체마다 생성기가 정한 샘플과 기대 바이트(16진)를 C++ `Src/Server/ZoneServer/Tests/Gen/<그룹>BytesTest.cpp`(ZoneTests, `Tests::CheckWireBytes`, `WireBytesCheck.h`)와
  C# `Tools/ClientTests/Gen/<그룹>BytesTests.cs`(`PacketBytes.Check`)에 같이 낸다 -- 쓰기·읽어 다시 쓰기·한 바이트 모자라면 실패·고정 크기를 보고, 두 언어가 같은 16진과 맞으면 서로도 같다.
  패킷 예산(상한대로 채운 본문 ≤ 본문 상한 - 봉투 18)은 생성기가 계산한다: 클라이언트가 보내는 패킷(PacketId 대역 이름이 C2)은 64KB, 나머지는 1MB. 두 값은 `limit.yml`의 `MaxClientSendBodyBytes`·`MaxFrameBodyBytes`(C++ `Common::k...`, C# `Packets....`)이고 생성기가 그 값을 읽는다(없는 SelfTest 사례는 같은 기본값). 값은 두 테스트가 지킨다(`WireBytesCheck.h` static_assert, `PacketLimitTests`).
- **CodeGen 3단계 = 데이터 테이블**(2026-12-06): `Shared/Data/*.csv` 읽는 코드의 원본은 `Shared/Schema/game-data.yml`(표 하나에 `name`·`csv`·`table`·`key`·`keyDup`·`refNoun`·`testDefault`, 언어마다 `cpp`/`cs` = false 또는 `row`·`spec`·`hooks`, 열마다 `type`(정수·float·string·id·yml 열거형 snake/exact/number·`list<정수|id>`)·`min`/`max`(숫자 또는 상수)·`minCount`/`maxCount`·`unique`·`label`·`default`(열 없음)·`empty`(빈 칸)·`optional`·`with`·`ref`·언어별 필드 이름/false, 형식 설명은 그 파일 맨 위).
  출력은 yml 하나 → C++ `Src/Server/ZoneServer/Src/Data/Gen/GameData.h·.cpp`(ZoneServer 전용, ZoneServer.vcxproj 에 파일로 넣었다), C# `Src/Client/Scripts/Net/Gen/GameData.cs`. 생성물: 표마다 행 구조체(`ZoneRow`… csv 그대로, C# 은 `readonly partial record struct`),
  표 클래스(`Load` = 형식·범위·열거형·목록·선택 열·키 겹침, 오류 문구는 손 코드 시절 그대로 "파일:줄 열 이유" → 끝에 `OnLoaded` 훅, `Find`/`All` = 공개 타입, `FindRow`/`Rows` = 행, `Where(index, 열)`),
  `GameData`(멤버·`Load`·`LoadFromText`·`kFlatLevelsCsv`·`Get<T>`/`GetAll<T>` 분기 -- 공개 타입과 행 둘 다 찾는다, 열의 `ref` 검사 → `PostLoad` → C# 은 `Verify` → 전역).
  **사람 코드는 훅뿐이다**: 표 안 특수 검사·공개 타입(spec: `ZoneDef`·`MonsterSpec`·`ZoneSpawnList`·`ClassSpec`·`Common::SkillSpec`·`LevelSpec`) 만들기는 `OnLoaded`, 표 사이 검사·파생 값은 `PostLoad`
  -- C++ `Src/Server/ZoneServer/Src/Data/<표 클래스>.cpp`(+ 부르는 순서 `Data/PostLoad.cpp`), C# `Src/Client/Scripts/Net/<표>.cs` partial(+ `Net/GameData.cs` 의 `PostLoad`, 모델 파일 검사는 클라이언트만 `Game/GameData.cs` 의 `Verify`).
  공개 타입이 따로 없으면 행 자체가 공개 타입이다(C# 은 행 이름을 공개 타입 이름 `MonsterLook`·`ClassSpec`·`LevelSpec`·`ZoneLayout.Zone` 으로 두고 partial 로 멤버를 더한다).
  보스 `area_skill` 은 "있나 + 자기 둘레 원인가"를 한 문구로 보므로 ref 를 걸지 않고 `MonsterTable::PostLoad` 가 본다. 기술 열 조합 검사는 `ValidateSkill`(Data/SkillTable.h, C# `SkillTable.Validate`).
  읽은 값이 손 코드 시절과 같은지는 ZoneTests `GameDataSnapshotTest`(바꾸기 전 코드에서 먼저 통과)와 같은 값의 ClientTests `GameDataSnapshotTests`가 본다.
- **테스트는 핵심 기능만 지킨다**(2026-12-10 사용자 결정): gtest 는 "핵심 기능이 바뀌지 않았나"를 보는 용도다. 남기는 범위는
  Core 테스트 전부(이미 있는 것 그대로, 데드락 재현 포함), Zone 핵심(UnitOfWork 커밋·롤백, 아이템 드롭·줍기·가방·재화·상점,
  전투 판정, 존 이동), World DB 트랜잭션과 로그인 흐름 핵심, 패킷·데이터 생성 결과(바이트·스냅샷). 기능을 더할 때마다, 리뷰 지적마다 테스트를 쌓지 않는다.
  리뷰 지적의 사실 확인 TC 는 계속 쓰되 이 범위 밖이면 확인이 끝난 뒤 지운다(결과는 code-review 기록에 남긴다).
- 테스트가 실패하면 테스트를 고치기 전에 Core 동작부터 의심한다(예: 연결이 산 채 `Service::Stop` 하면 상대가 끊김을 못 받던 버그를 테스트가 찾았다).
- **제출 zip은 서버 코드만 넣는다**(2026-12-18 사용자 결정). 문서는 안내 PDF 하나뿐이고 README·Docs·Client·Tools는 넣지 않는다.
  1. `git archive --prefix=game-servers/ HEAD Directory.Build.props vcpkg.json Src/Server Shared Scripts/start-servers.ps1 Scripts/stop-servers.ps1 Scripts/zone-servers.ps1 ':(exclude)Src/Server/Sql/README.md'`를 푼다.
  2. 푼 사본의 `Src/Server/Server.slnx`에서 `/Tools/`(CodeGen) 폴더 항목을 지운다(Tools가 없어 VS에서 "로드 안 됨"으로 보인다).
  3. `game-servers/` 맨 위에 bat 3개(`1_VS2026으로_열기.bat`, `2_서버_실행.bat`, `3_서버_종료.bat`)를 넣는다. 원본은 `Interview/resume/game-servers-guide/bat/`.
  4. zip 최상위는 `00_포트폴리오_안내.pdf`(원본 `Interview/resume/game-servers-guide/guide.html`) + `game-servers/`. 압축 전에 `.out`·`.vs`를 지운다.
  5. zip 안 경로는 `/`, 이름은 UTF-8 표시로 만든다. PowerShell 5.1의 `ZipFile.CreateFromDirectory`는 경로를 `\`로 써서 쓰지 않는다(항목마다 `CreateEntryFromFile`에 `/` 경로를 준다).
  - DB(SQL Server)가 없어도 서버 6개는 뜨고 Zone 등록·서버 간 연결까지 된다(2026-12-18 확인). CLAUDE.md는 넣지 않는다.
- `.ps1`은 UTF-8 **BOM 있음**(Windows PowerShell 5.1이 BOM 없는 한글을 CP949로 읽는다). 나머지 소스는 BOM 없음.
- DB 접근(ODBC 커넥션·풀·커맨드·예외)은 `Core/Src/Db`에 있다(2026-12-03 World에서 옮김). SP 이름과 결과 해석은 서버 쪽이다.
  커넥션은 `Core::DbConnectionPool`이 소유한다. `thread_local` 객체로 되돌리지 않는다(스레드 종료 때 ODBC 교착, 2026-12-03 수정).
  밖에서 연 트랜잭션 안에서 SP가 제약 위반을 만나면 RETURN 코드가 아니라 3998 오류(`DbException`)로 온다(XACT_ABORT, DbTests 확인).
- **C++23을 적극 쓴다**(2026-12-03 사용자 요청). 프로젝트 설정 `stdcpp23`은 `/std:c++23preview`이고 MSVC 14.51에서 확인한 것:
  `std::out_ptr`(C API가 채우는 핸들을 `unique_ptr`로 바로 받기), `std::views::enumerate`·`zip`·`chunk`·`repeat`·`join`,
  `std::ranges::to`, `std::expected`, `std::to_underlying`, `std::unreachable`, `std::print`, deducing this, `std::flat_map`, `std::generator`,
  `std::mdspan`과 다차원 첨자 `grid[row, column]`, `std::views::cartesian_product`.
  같은 일을 하는 옛 문법보다 짧고 의도가 드러나면 23 문법을 쓴다(인덱스 루프 → `enumerate`, 수동 배치 루프 → `chunk`, 핸들 가드
  구조체 → `unique_ptr`+`out_ptr`, 판정 결과+거절 이유 → `std::expected`). 새 표준 헤더가 필요하면 4개 pch에 같이 넣는다.
  중괄호 목록 → `std::span` 변환은 C++26이라 안 된다. `near`·`far`는 windows.h 매크로라 이름으로 쓰지 않는다.
- **채널**(2026-12-03): 특정 존이 몰릴 때 나누려는 것이고 클라이언트는 채널을 모른다(채널 변경 요청 없음). Zone 프로세스 하나 =
  채널 하나(`ZoneServer 1,2 --channel=N`, 기본 1, 로그 `_chN`). World의 `ZoneRegistry`가 `ZoneKey{zoneId, channel}`로 존과 인원을
  들고 `PickChannel`로 고른다: 입장은 1채널 우선, 핸드오프는 지금 채널 우선, 정원(`channels.capacity`) 이상이면 가장 한산한 채널
  (같으면 번호 작은 쪽). 정원은 넘을 수 있는 기준이라 거절하지 않는다. 노드 번호는 `100 + (채널-1)x10 + 최소 zoneId`(`Common::ZoneNodeId`,
  채널 10까지). 같은 zoneId의 다른 채널에서 늦게 온 메시지는 세션 비교로 버린다. 실행은 `start-servers.ps1 -Channels N`.
- **시야(AOI)·전투·몬스터**(2026-12-03): Zone마다 `AoiGrid`(25 단위 칸, 대칭). 두 단계다(2026-12-04): **Near**(칸 거리 1, 3x3)는
  이동 틱마다·공격·피격까지, **Far**(칸 거리 2, 5x5 테두리)는 이동을 `intervals.far_move_ticks`(4 = 200ms)틱마다 그 사이 마지막
  위치만(`MoveComponent::TryTakeMovedForFar`), 죽인 한 방·부활만(`NotifyVisible`). 출현·사라짐은 5x5 경계, Far→Near로 들어오면
  출현 통지를 다시 보내 묵은 상태를 맞춘다(`MoveResult::promotedUnits`). 몬스터 대상 찾기는 `Near()` 그대로. 격자를 쓰는 곳은
  `Zone::UpdateAoi`(TICK, 병렬 틱이 끝난 뒤) 하나다. 채팅만 존 전체. 출현·사라짐·**이동**은 틱 끝(`UpdateAoi`)에 받는 사람마다 한 통씩 모아 BROADCAST
  레인으로 보내고 바로 Flush 한다. 이동 목록은 받는 사람이 선 칸마다 한 번 만들어 그 칸 사람들에게 같은 바이트로 보낸다(훑는 도중 칸을 옮긴 사람만 따로,
  받는 사람마다 내용·순서는 같다, 2026-12-11 성능 P-01, `Docs/move-notify-per-cell.html`). 격자 쓰기 잠금 안에서는 격자를 바꾸며 생긴 출현·사라짐을 순서대로 기록만 하고, 받는 사람별 통에 넣기(`Describe`)는 잠금 밖, 이동 알림 받는 사람 모으기는 읽기 잠금이다(쓰기 잠금은 입·퇴장 몫과 고스트 조각·칸 옮기기 몫 두 번, 2026-12-11 성능 P-09, `Docs/aoi-tick-locks.html`). 이동 표시가 없는 유닛(룻·쉬는 몬스터·선 사람)은 이동 칸을 잠그지 않고 건너뛴다: 이동 칸이 이동 표시를 바꿀 때마다 유닛의 원자값 사본(`Unit::HasMoveMark`)을 같이 맞춘다(P-11). 위치도 같은 식으로 원자값 사본(`Unit::GetPositionUnlocked`)을 들고, 쉬는 몬스터의 대상 찾기는 이것으로 거리를 먼저 재 어그로 밖 플레이어의 칸을 잠그지 않는다(P-14, `Docs/monster-tick-checks.html`). 이동은 입력마다 보내지 않는다: BASIC은 요청을 검사(`MoveValidator`)·기록하고, 그 틱에 확정된 위치
  (`MoveComponent::TakeMovedState`, 안에서 `TryTakeMoved`·Far 틱이면 `TryTakeMovedForFar`)만 `Z2CMoveNotify`(목록, 자기 이동 확인 포함)로 나간다(2026-12-03, 500명 부하 멈춤 해결,
  `Docs/send-batching.html`). 존 틱은 50ms(20Hz), 클라이언트 이동 전송 주기와 같다. 클라이언트는 입장
  통지에서 지금 시야를 "다시 확인할 것"으로 표시하고 0.5초 안에 출현 통지로 다시 오지 않은 것만 지운다(깜빡임 방지). 그래서 입장
  통지가 출현보다 먼저 나가야 한다(`ZoneProcessor::HandleEnterZone` 순서).
  전투는 2단계로 플레이어·몬스터가 같은 길(`Zone/CombatResolver`): 1단계 `Request`(공격자의 주인 레인)가 생존 → 대상 →
  대상 생존 → 사거리 → 쿨다운 순으로 보고 `PendingHit`을 큐에 넣고, 2단계 `Resolve`(존 틱, 유닛 병렬 틱 뒤 한 스레드)가 대상을
  다시 찾아 HP를 깎고 통지한다. 기술 수치는 `Shared/Data/skills.csv`(서버 `Data/SkillTable`, 클라이언트·봇 `Net/SkillTable.cs`, 직업은 `classes.csv`의 `skills` 열로 id를 고름),
  상한은 `Common/Src/Combat.h`. HP는 존을 옮기면 다시 찬다.
- **기술**(2026-12-06, `Docs/combat-sync.html`): 모양 single·circle·fan·line(`Zone/SkillArea`), 시전(`cast_ms`)은 시작 때 `Z2CSkillNotify` CastStart(조준 고정) → 끝나면 동작 시작, 타격 시각(`hit_times_ms`)마다 판정, 서버 확정 위치가 `kCastMoveTolerance` 넘게 바뀌면 CastCancel(쿨다운은 시작 때 쓰고 안 돌려줌).
  투사체는 Launch 통지 후 거리/속도 뒤 판정(쏜 사람이 죽어도 닿음).
  **보는 방향·대상 없는 시전·타격 시각**(2026-12-16, B1): `C2ZAttack` 끝에 `aimDir`(`Direction`, 길이 1, `kAimDirectionTolerance` 0.01 밖·NaN 이면 `BadAim`(9), 대상이 있어도 본다 -- 클라이언트·StressBot·BotServer 는 대상 쪽 또는 보는 방향을 늘 채운다). 조준점이 아니라 방향인 까닭: 서버는 자기가 아는 시전자 위치에서 잰다. fan·line·circle+target 은 대상 0 이면 그 방향으로(원은 그쪽 range 앞이 중심, `RequestSkill` 의 `aimDir`), single 은 대상 필수(NoTarget). 대상이 있으면 지금처럼 대상 자리.
  `skills.csv` `hit_times_ms`(`list<int32>` 1~`kMaxSkillHits` 8개, 커지는 순서, **동작 시작 = 시전 끝부터** ms, self 는 0 하나, 옛 클라이언트 전용 `hit_ms` 값을 그대로 옮김) → `Common::SkillSpec::hitTimesMs`·`hitCount`(0 = 표 없이 만든 수치 = 동작 시작 순간 한 번, `HitCount()`·`HitTimeMs(i)`·`HasDelayedHits()`). 범위 기술은 시전 큐(`PendingCast` `castEndAt`·`nextHit`·`isSwinging`)가 시전 뒤에도 남아 타격 시각마다 `Fire`(고정 조준, 그때 모양 안 대상을 다시 찾음), 시전 중 표시(`Casting` 거절)는 마지막 타격까지. 움직임 취소는 시전 동안만, 쓰러짐·존 이동은 남은 타격도 멈춘다(CastCancel). single 은 사거리를 요청 때 보고 타격 시각마다 `PendingHit` 하나(공격자가 쓰러지면 버림). 첫 타격이 0 보다 늦으면 동작 시작 때 `Z2CSkillNotify` `Swing`(4, durationMs = 첫 타격까지). 몬스터 기본 공격·보스 광역은 0 이라 바뀌지 않았다. 클라이언트는 Swing(남)·예측(나)으로 먼저 튼 동작을 결과로 다시 틀지 않아 두 번 늦추지 않는다(`WorldScreen.HitTiming.cs`), 시전 잠금(`CastLock`)은 시전 + 마지막 타격. 플레이어 공격만 `kClientLagSlack`(1.5) 여유, 닿는 곳 상한 `kMaxPlayerAttackRange`(20.5) = 25 - 고스트 3 - 지연 1.5. 범위 대상은 모양을 잰 시전자 자리(고정 조준이면 시작 자리, 동작 중 걸어가도 그대로) 칸의 Near에서 찾아 `RequestArea`(고스트는 Outgoing, `AoiGrid::NearAt`). 몬스터 기본 공격은 예약 번호 `kMonsterAttackSkill`(255, 수치는 monsters.csv).
  넉백(2026-12-13): `skills.csv` `knockback`(+ 공격자 반대로 밀기, - 끌어당기기, 서버 전용 열)을 판정 때 `PendingHit::knockback`에 싣고, `Resolve`가 살아남은 이 존(Local) 대상을 `CombatResolver::KnockBack`으로 옮긴다(방향은 판정 때 공격자 위치 → 지금 대상 위치, 끌기는 공격자 3 앞에서 멈춤, 존 안으로 자름). 몬스터는 `Teleport` + AI 0.4초 멈춤(`EMonsterActivity::Knocked`), 플레이어는 `MoveComponent::ForcePosition`(보정 기다림을 `EMoveReject::Knocked`로 시작 -- 클라이언트·StressBot 이 밀린 좌표를 바로 되보내야 끝난다, BotServer 는 되보내지 않아 1초 뒤 보정으로 맞춘다). 보스·dummy·Incoming 은 옮기지 않는다. 보스 땅 찍기는 +12. 옮긴 자리는 `Z2CAttackNotify::knockTo`(안 밀렸으면 targetAt, 통지를 새로 만들면 꼭 채운다)로 가고 클라이언트는 `CharacterView.KnockTo`로 0.18초 미끄러지게 그린다(요약 `knockbacks`·`knockedMe`).
  회피(2026-12-13): `C2ZDodge{to}`(WASD 두 번·Space, 기사 구르기·마법사 점멸 연출). 클라이언트는 안 보낸 걸음을 먼저 보내고 회피를 보낸 뒤 바로 도착 자리로 옮긴다(같은 연결 순서라 서버도 그 순서로 잰다). 서버 BASIC `MoveComponent::HandleDodge`: 전투 칸 `TryBeginDodge`(쿨다운 `kDodgeCooldownMs` 1초, 받은 시각 흔들림 여유 200ms) → 이동 칸 `TryDodge`(이동 예산 대신 `kDodgeDistance` 18, 보정 기다림 중이면 거절) → 받으면 `kDodgeInvulnMs` 400ms 무적(`TakeDamage`가 판정 시각으로 보고 `isDodged` -> 피해 0 통지, 넉백 없음, 존 로그 `시전` 줄 `DodgedHits`), 거절이면 무적을 거두고 `Z2CMoveCorrect`(`DodgeNotReady`·`TooFar`). 상수는 `move.yml`. 확인용 `--dodge`(`--fight` 자리에서 2.5초마다 좌우), 요약 `dodges`·`dodgedHits`.
  **새 판정 모양**(2026-12-17, B2, 수치는 샌드박스 m x 4 + 대상 반지름 0.5): `skills.csv` 새 열 `count`·`spread_deg`·`chain_range`·`caster_move`(`ESkillMove` none·lunge·charge·blink)·`move_distance`·`move_from_ms`·`move_to_ms`(기본 1·0·none). ① 직선 투사체 = line + `projectile_speed`(`IsStraightProjectile`): 쏘는 순간 직선 위 대상을 정하고(`max_targets` 1 이면 처음 하나, 0·여러 개면 관통) 거리/속도 뒤에 맞힌다, `count` 개를 `spread_deg` 로 퍼뜨린다, Launch 통지는 투사체마다(target = 첫 대상 또는 0, aimAt = 멈추는 자리). 쏜 뒤 비켜서 피할 수는 없다(회피 무적은 통한다). ② 레이 = line + `max_targets` 1(새 코드 없음). ③ 연쇄 `ESkillShape::Chain`(5): 앞쪽 부채꼴(range·angle) 안 가장 가까운 대상 → 앞 대상에서 `chain_range` 안 가장 가까운 다음 대상, 모두 시전자에서 range 안, 같은 대상 두 번 없음, 한 번 튈 때마다 `kChainStepMs` 100 늦고 피해 x `kChainDamageFalloff` 0.8. 뒤 타격도 남은 타격이라 시전자가 쓰러지거나 떠나거나 존 이동을 시작하면 버린다(`PendingHit::shouldStopWithCaster`, 떠난 뒤 같은 id 로 다시 들어온 다른 객체도 떠난 것으로 본다 -- `PendingHit::casterObject`). 대상마다 한 번 맞으므로 넉백은 대상마다, 기준은 시전자. ④ 시전자 이동(`CombatResolver::Lunge`·`MoveCaster`): 요청 순간(BASIC) 서버 위치를 넉백과 같은 `ForcePosition`(플레이어)·`Teleport`(몬스터)로 옮기고 `Z2CSkillNotify` `Move`(5, casterAt 출발·aimAt 도착·durationMs = move_to_ms)를 먼저 보낸다 -- 본인 클라이언트·StressBot·BotServer 가 aimAt 을 되보낸다(D단계부터 BotServer 도). lunge·charge 는 보는 방향으로 가다 앞 대상에서 `kLungeContactDistance` 5 앞에 멈추고 모양은 도착 자리에서 잰다, charge 는 닿으면 첫 타격을 닿는 순간으로 당긴다(0 으로 당겨져 바로 판정하면 시전 중 표시도 바로 푼다), blink 는 self 모양(효과 없음). 존 안으로 자르므로 존 이동은 없다. ⑤ 끌어당기기 = 음수 넉백, 원 모양 넉백 기준은 원 중심(그 밖은 공격자). ⑥ 운석 = 시전(cast_ms). 여러 번 때리는 기술은 마지막 타격만 민다. 테스트 `ZoneTests` `SkillShapeTest.cpp`(틀 `SkillZoneFixture.h`).
- **고스트(경계 너머 보이기)**(2026-12-04): 존 경계에서 `Common::kGhostBand`(50 = 시야 5x5 반지름) 안의 플레이어·몬스터를 옆 존에
  복제한다. 보내는 존은 틱마다 띠 안 전부를 한 벌(`Z2WGhostSync`, 상태 기반, 많으면 조각 + `last`)로 올리고, 그 유닛들의 공격·피격·부활
  통지(`Zone::NotifyNear/NotifyVisible`이 띠 안이면 같이 싣는다)도 같은 조각에 싣는다. 경로는 `ghost.route`: `world`(경로 A, World의
  `HandleGhostSync`가 링크 레인에서 같은 채널의 옆 존마다 `FilterGhostSyncFor`로 골라 넘긴다) / `off`. 받는 존은 격자를 띠만큼 넓혀
  두고 `GhostUnit`(종류 Ghost, 컨테이너 밖 -- 틱·FindUnit·대상 찾기·받는 사람에서 빠짐)을 넣어 평소 Near/Far 통지를 그대로 탄다.
  조각은 LB → TICK(`EZoneMsg::GhostSync`)로 넘어가 다음 `UpdateAoi`에서 반영한다. 존 이동 깜빡임 방지: 들어온 사람은 고스트 자리에
  `AoiGrid::TryReplace`로 끼우고, World의 퇴장 지시 이유가 존 이동(`W2ZLeaveZone::reason` = Handoff)인 사람은 고스트로 바꿔 끼워 `kGhostLingerTicks`(1초) 남긴다(존 이동 중 표시
  `handingOff`인 고스트도 빠지면 남긴다). 받는 LB가 보낸 시각으로 지연을 재 10초마다 `고스트 지연`(Count·AvgMs·P50Ms·P99Ms·MaxMs)을
  남긴다. 클라이언트는 다른 존 유닛 이름 앞에 `[존 N]`.
- **경계 너머 전투**(2026-12-06, 설계 결정 `Docs/zone-boundary-combat.html`): 고스트도 때린다. `CombatResolver::Request`가 대상이 컨테이너에 없으면
  격자의 고스트(`Zone::FindGhost`)로 생존·사거리(+ `Common::kGhostRangeSlack` 3)·쿨다운을 보고 `PendingHit::ERoute::Outgoing`으로 넣고, `Resolve`는
  깎지 않고 `Zone::ForwardHit` → 같은 틱 `BuildGhostSync`가 고스트 표에서 원래 존을 골라 조각의 `hits`(`Common::GhostHit`)에 싣는다(고스트가 없거나
  남겨 둔 것이면 버림). World는 `FilterGhostSyncFor`에서 타격을 `targetZone`으로만 고른다. 받는 존은 다음 틱 유닛 틱 직후·`Resolve` 바로 앞(`Zone::Tick`)에서 꺼내
  `EnqueueIncoming` → 그 틱 `Resolve`가 사거리 재검사 없이 깎는다(대상 없음·존 이동 중·이미 쓰러짐은 버림, 원격 공격자는 "이미 죽었나"를 건너뛰어 서로 동시에 죽을 수 있다).
  결과 통지는 평소 고스트 이벤트로 돌아간다. `Z2CAttackNotify` 뒤에 판정에 쓴 두 위치(`attackerAt`·`targetAt`)가 붙는다. 집계는 10초마다 `경계 타격` 로그
  (Sent·DroppedAtSource·Applied·DroppedAtTarget). 테스트 몹은 `monsters.csv`의 `dummy`(서 있기만, `CombatComponent` isImmortal = HP가 바닥나면 다시 참),
  `spawns.csv`의 x·y 줄(존 왼쪽 아래 기준, count 1)로 존 2·4 경계 양쪽에 선다. 마을에는 훈련장 허수아비(`monsters.csv` 20, dummy) 4마리만 둔다(2026-12-16 사용자 결정). **훈련장**(`training_areas.csv`, 존·가운데·반폭·반높이, 생성기가 만든다): 존이 뜰 때 `ConfigureZone` → `Zone::SetTrainingAreas`(월드 좌표), `CombatResolver::ResolveHit`이 깎는 순간의 대상 위치가 그 안인 플레이어는 `TakeDamage(..., isImmortalNow)`로 테스트 몹처럼 다시 찬다(재현: `AttackTest.PlayerInsideATrainingAreaRefillsInsteadOfDying`). 클라이언트는 바닥 색·"훈련장" 글씨. 클라이언트: F4 전투 표시(`CombatOverlay`), P PvP, 확인용 `--fight`(제자리 자동 공격)·`--pvp`.
  몬스터가 경계 너머 플레이어를 때리는 방향(보스 광역 포함)은 아직 없다. 플레이어 범위 기술은 경계 너머 몬스터 고스트마다 같은 Outgoing 길이다.
- **직업**(2026-12-06, `Docs/classes.html`): 기사·마법사·궁수(2026-12-17 B2), 수치는 `Shared/Data/classes.csv`(서버 `Data/ClassTable` → `ClassSpec`, 클라이언트·StressBot `Net/ClassTable.cs`), id·key는 `Common::ECharacterClass`와 같아야 한다.
  없는 이름 + 직업 없는 `C2WLogin`은 계정을 만들지 않고 `LoginClassRequired`(307) → 클라이언트 직업 선택 화면이 직업을 실어 다시 보낸다. `players.class_id`(기존 계정 기사, `players.sql` 맨 앞 `COL_LENGTH` 마이그레이션) → `usp_players_load` ④ → `W2ZEnterZone::characterClass` → 플레이어 `variant`. 직업 기술은 두 열이다(B2): `basic_skills`(기본 공격 연타 단계 1~`kMaxClassBasicSkills` 3개, self 금지) + `skills`(퀵슬롯 기술 0~`kMaxClassSkills` 12개, 두 열에 같은 기술 금지) -- 서버 `ClassSpec::skills` 앞 `basicSkillCount` 개가 기본 공격(`BasicSkills()`·`QuickSkills()`), 두 열 밖 기술은 `UnknownSkill`. 서버는 연타 순서를 강제하지 않는다(단계마다 쿨다운만, 한 단계만 되풀이해도 연타보다 약하게 쿨다운을 잡았다). 클라이언트 조작(2026-12-17 C1): 좌클릭 = 기본 공격(기사는 연타 3단계, `Game/BasicCombo.cs`), 아래 퀵슬롯 1~0(기본 = 퀵슬롯 기술 차례대로, 5 = HP 물약, 6 = MP 물약, `Game/QuickSlots.cs`), K 기술 창에서 끌어 놓기, 배치는 캐릭터마다 `user://quickslots/<playerId>.txt`(서버 저장 없음). 기술은 모두 보는 방향(`aimDir`, 대상 0)으로 쓴다. 걷기 9.6/s, Shift 달리기. C# `ClassSpec.Skills`는 직업 기술 전부(`BasicSkills` 다음 `QuickSkills`, 서버 `ClassSpec::skills`와 같은 순서)이고 클라이언트·StressBot 의 기술 칸 번호가 이 순서다(2026-12-17 D). 궁수(3)는 기술 없이 기본 공격 화살(30, 즉시 맞는 직선 레이, 클라이언트는 빠른 화살로 그린다) 하나, 모델은 polyfork dryad-hunter-base 로 만든 `archer`(쏘기 클립 Pistol shoot 의 활 각도는 `models.json` `heldFix`(노드·손잡이 pivot·클립별 YXZ 각도)를 `build-models.mjs`가 클립 트랙으로 굽는다, 2026-12-17 C2). DB `ck_players_class` 는 (1, 2, 3)(`players.sql` 의 "정의가 다를 때만 교체" 배치).
- **Unit 컴포넌트**(2026-12-03): 유닛마다 고정 칸 배열(`EUnitComponent`, `Unit/UnitComponent.h`), 칸마다 `RwLocked` 하나, 유닛
  전체 잠금은 없다. 칸은 생성자에서만 채운다(`AddComponent`), 꺼낼 때 `Get<T>()`/`Find<T>()`. 틱 방식 `ETickMode`
  None/Read/Write/Self(Self는 컴포넌트가 스스로 잠금). 이동 `MoveComponent`, 전투 `CombatComponent`(HP·쿨다운), 몬스터만
  `MonsterAiComponent`. 컴포넌트가 받는 클라이언트 패킷은 그 컴포넌트가 `RegisterHandlers`로 등록한다. 콘텐츠(우편·재화·가방·레벨)는
  아래 Player 모델 칸으로 둔다.
  **한 칸에서 값 여러 개를 같이 읽을 때는 그 칸에 "묶어 읽기" 함수를 두고 `->` 한 번으로 부른다**(2026-12-05 사용자 결정, 리뷰 C1-09).
  `RwLocked`의 `->`는 부를 때마다 따로 잠그므로 `combat->IsDead()`, `combat->GetHp()`를 이어 쓰면 잠금이 여러 번이고 값끼리 시점이 다르다.
  ```cpp
  // 칸: 같은 시점 값을 이름 있는 작은 구조체로(계산도 같이). 구조 분해도 된다.
  struct HpView { int32_t hp; int32_t maxHp; bool IsDead() const; float Ratio() const; };
  HpView GetHpView() const noexcept { return {_hp, _maxHp}; }
  // 쓰는 곳: 잠금 한 번, 식이 끝나면 풀린다
  const auto hp = owner.Get<CombatComponent>()->GetHpView();
  ```
  돌려주는 값은 이름 있는 구조체를 먼저 쓴다(`[a, b, c]` 순서를 맞춰 받는 tuple보다 덜 틀린다). 묶어 읽기 함수는 잠금을 겹치지 않게 칸마다 따로 부른다.
  **잠금은 한 줄이 기본이다**(2026-12-05 사용자 결정): `x.WLock()->F()` / `x->F()`(읽기, const 함수만) -- 한 줄 실행하고 바로 풀린다.
  같은 객체의 여러 단계(확인 후 변경 포함)는 그 칸의 묶음 함수로 만들어 한 줄로 부른다(`x.WLock()->TryTake()`) -- 변수로 받은 잠금과
  성능·원자성은 같고, 잠금 범위가 함수 안에 고정되며 그 안에서 다른 객체를 잠글 일이 없다. **변수로 받는 잠금(`auto lock = x.WLock();`)은
  두 객체에 걸친 원자 처리에서만** 쓰고 그 자리에 이유를 주석으로 단다(예: `PlayerLoot` 룻 칸을 쥔 채 지갑·가방에 넣기).
  한 식 안에서 서로 다른 객체 잠금 두 개(`a.RLock()->F(b.WLock()->G())`, `a->F(b->G())`)는 교착 패턴이다(재현 `SyncTests` `RwLockedDeathTest`,
  설명 `Docs/rwlock-read-deadlock.html`) -- 먼저 값을 읽어 지역 변수에 두고 넘긴다. 이 모양과 범위 for 의 범위 식 잠금은
  `Scripts/check-locks.mjs`가 QA에서 찾는다(일부러 쓴 식은 시작 줄 바로 위에 주석 한 줄 `// lock-ok: 이유`, 검사기 자체 시험은 `Scripts/check-locks-test`). 잠금을 쥔 채 다른 칸 잠금·`Tick`·통지를 부르지 않는다.
  **잠금을 겹쳐 잡는 순서 규칙은 일부러 정하지 않았다** -- 부하 테스트에서 데드락이 나면 덤프로 찾아
  고치고 그때 규칙을 정한다(2026-12-03 사용자 결정).
  몬스터는 `Monster`(RUID unitId, 칸만 채움) + `MonsterAiComponent`(행동 트리, `IMonsterWorld`만 앎 → 가짜 세계로 테스트). 존마다
  `Shared/Data/spawns.csv`(존마다 종류·마리 수, 존 하나 합계는 `zones.csv` `max_monsters`까지 -- `zone.cfg` `spawn.scale`이 1보다 크면 마리 수에 배수를 곱하고 상한은 보지 않는다, `BuildZoneSpawnList`)대로 종류를 번갈아 섞어 존 전체에 격자로 흩어 세운다(존 한 변 400 = 시야 칸 16개, F3 시야 격자 표시). x·y를 적은 줄은 정해진 자리다(지금 배치는 전부 이것, 맵 배치는 `Docs/zone-layout.html`):
  count 1이면 그 점에 한 마리(radius를 적으면 로드 오류, `spawn.scale` 을 곱하지 않는다), count 2 이상이면 `radius`(필수) 원 위에 고르게(몰이 스폰), `respawn_ms`·`corpse_ms`는 그 자리들만의 부활·시체 시간(비우면 기본 5초·3초, 격자 줄에 적으면 로드 오류). 몬스터 서버를 따로 두지 않고 Zone TICK에서 돈다.
  **데이터 테이블은 전역 GameData 하나, Load → PostLoad 두 단계다**(2026-12-05 사용자 결정, CSV를 읽는 곳은 모두 이 모양):
  서버 `Data/GameData::Load(dir)`, 클라이언트·StressBot `GameData.Load(dir)`(C# `GameClient.Net.GameData`)를 화면·네트워크보다
  먼저 부른다. **Load** = 표마다 형식·범위·같은 표 안의 겹침(+ `OnLoaded`), 다 읽은 뒤 열의 `ref` 검사(spawns의 존·몬스터, classes의 기술), **PostLoad** = 표 사이 특수 검사와 2차 가공(보스 광역 기술,
  직업 기술 수치, 존별 스폰 순서 `ZoneSpawnList`), 클라이언트는 그 뒤 `Verify`(모델 파일). 읽는 코드는 위 "CodeGen 3단계". 틀리면 파일:줄과 함께 종료 코드 1로 뜨지 않고 전역은 그대로다.
  쓰는 쪽은 **`GetGameData().Get<행 타입>(id)`**(클라이언트 `GameData.Instance.Get<T>(id)`) -- 읽기 전용 const 행, 없으면 nullptr.
  행 타입 하나 = 표 하나(`using Key = ...`), 없는 표는 컴파일 오류. 서버 GameData는 `static unique_ptr<const GameData>`, 서버 스레드 전에 읽어 잠금 없이 읽는다.
  존 배치는 `Shared/Data/zones.csv`(id·column·row·size·max_monsters, 클라이언트·스크립트만 읽는 server(기본 실행 묶음)·ground(바닥 색), 행 0이 위쪽, 빈 칸 없는 격자, 한 변은 시야 칸 25의 배수) → 서버 `Data/ZoneTable`,
  클라이언트 `Net/ZoneTable.cs`(좌표 셈은 `ZoneLayout`, 전역 GameData 의 존 표). 실행 인자 담당 존("1,2")도 zones.csv에 있어야 한다. **표를 늘리면 `Shared/Schema/game-data.yml`에 표 하나 → `Scripts/codegen.ps1` → 특수 검사·파생 값이 있을 때만 훅 파일(C++ `Data/<표 클래스>.cpp` + vcxproj 한 줄 + `Data/PostLoad.cpp` 한 줄, C# partial)**. 행만으로 되면 사람 코드 없이 `Get<행>(key)`.
  종류는 `Shared/Data/monsters.csv` 한 줄 = `MonsterSpec` 하나(id = `Common::MonsterTemplateId`, 수치·공격·드롭). `Data/MonsterTable`이 기동 때 읽고(틀린 값은
  `Core::CsvFile`이 파일·줄 번호와 함께 던져 기동을 멈춘다) 전역 GameData가 프로세스 끝까지 들고 있다(`MonsterSpawner`가 행 주소를 든다). id는 출현 통지의
  `variant`로 가고 클라이언트 `Net/MonsterTable.cs`(행 `MonsterLook`)가 같은 csv에서 이름·모델·키를 고른다. 서버가 안 쓰는 열(name·model·height)은 서버가 무시한다.
  드롭은 그 행의 gold·drop_item(`LootSpawner::Drop(const MonsterSpec&)`).
  행동 방식은 `ai` 열(`EMonsterAi`: melee·ranged·coward·pack·patrol·boss·dummy, 열이 없으면 melee). 방식마다 트리 하나(`MonsterAiComponent::TreeFor`,
  상태 없는 트리를 같은 방식 몬스터가 같이 씀, 상태는 컴포넌트에)이고 뼈대(죽음 → 대상·줄 → 싸움 → 쉴 때)는 같고 싸움·쉴 때 가지만 다르다.
  보스 광역 공격은 `monsters.csv`의 `area_skill`(skills.csv 자기 둘레 원, boss 필수)이고 `IsSkillReady`로 쿨다운을 먼저 본 뒤 `RequestSkill`(시전 중엔 서서 기다림). pack의 동료 부르기는 남의 AI 칸을 틱 안에서 잠그면
  교착하므로 `Zone::RequestAssist`로 모았다가 `Resolve` 뒤 `ApplyAssists`에서 한 스레드로 넣는다.
  `Zone/MonsterSpawner`(TICK)가 자리마다 죽음 → 시체 3초(자리의 `corpse_ms`가 있으면 그 값) → `TryRemoveUnit` → 5초(`respawn_ms`) 뒤 **새 unitId로** `TryAddUnit`을 되풀이한다(같은 객체를 되살리지 않는다). 자리를 틱마다 훑지 않는다: 쓰러짐은 `CombatResolver::OnKilled`가 `MonsterSpawner::OnKilled`로 알리고, 스포너는 치울·다시 세울 시각 대기열에서 때가 된 것만 자리 번호 순으로 처리한다(룻 목록도 만기 순이라 앞부분만 본다, 2026-12-11 성능 P-15, `Docs/monster-tick-checks.html`). 몬스터를 다른 길로 쓰러뜨리거나 컨테이너에서 빼는 코드를 더하면 그 자리는 다시 서지 않는다.
  클라이언트 모델(`Src/Client/Assets/Models/*.glb`)은 polyfork 저폴리 모델(메시 CC BY 4.0, 출처 `LICENSE.md`)에 클립(CC0)을 넣은 것이다.
  `node Tools/Polyfork/build-models.mjs`가 `models.json`(이름 → polyfork id, idle·walk·attack·hit·die → polyfork 클립)대로 받아 만든다(손으로 고치지 않는다).
  바닥의 소품도 polyfork 소품(`models.json`의 `props`, 클립 없음, 실제 크기 그대로 `ModelLibrary.CreateProp`)이고 자리는 `props.csv`(클라이언트만, `Net/PropTable.cs`가 모델 파일·존 안인지 본다), 월드 바깥 큰 나무만 고정 시드 무작위다. 도구는 끝에 참조하지 않는 데이터를 뺀다(`compact`).
  카메라는 두 가지다(2026-12-05): 시야 격자(F3)를 켜면 5x5가 다 보이게 멀어지고 발밑 고리·이름표가 커진다, 끄면 가까이(캐릭터·전투). 시작은 켠 채, `--no-aoi`로 끈 채 시작.
  기술 연출(2026-12-17 C2)은 `Src/Client/Scripts/Game/Fx/`를 게임과 샌드박스가 같이 쓴다: `SpellVfx`(빛 도형), `SpellLooks`(화염구·운석·얼음 창·냉기·끌어당기기·점멸 크기와 시간), `FlyingProjectile`·`ProjectileLook`(직선 투사체 모델·긴 축), `SkillFx`(게임 화면: Launch·Swing·CastStart·맞은 통지에 맞춰 예약·취소). 기술마다 연출은 `skills.csv`의 클라이언트 전용 열 `fx`·`hit_stop_ms`·`shake`·`tint`(game-data.yml `cpp: false`)가 정한다. 돌진·점멸 미끄러짐은 Move 통지의 `move_from_ms`·`durationMs`에 맞춘다(`CharacterView.Dash.cs`). 가방·상점·퀵슬롯 칸은 마우스를 올리면 Godot 툴팁, 우클릭하면 같은 내용 패널(사용하지 않음, `Game/HudTooltip.cs`).
  `ModelLibrary`가 장면째 복제하고(+Z 앞인 모델을 +X 앞으로 돌림, 정점 색 켬) `CharacterView`가 튼다.
- **Player 모델 칸과 콘텐츠 파일**(2026-12-06 사용자 결정): Player 는 콘텐츠를 모른다. 모델은 Unit 컴포넌트와 같은 모양의 고정 칸
  (`EPlayerModel`, `Player/PlayerModel.h`, 모델마다 `kSlot`)에 하나씩. **잠금은 여러 레인이 만지는 모델에만**: `static constexpr bool kIsLocked = true;` 를
  적은 모델만 칸이 `RwLocked<T>`를 담고(값을 본다 -- `false`면 잠금 없음, 지금은 우편함 -- BASIC 요청 + TICK 만료), 적지 않은 모델(지갑·가방·레벨)은 그 사람 BASIC 레인 전용으로 값 그대로 담는다.
  꺼내는 법은 모두 같고(`player.Get<T>()`/`AddModel<T>()`, 빈 칸 Get = assert·abort, 입장 때 모든 콘텐츠의 Init 이 칸을 채우므로 빈 칸 경로는 없다) 돌려주는 타입만 다르다(`T&` / `RwLocked<T>&`).
  **다른 레인에서 만지게 되면 그 모델에 `kIsLocked`를 적는다** -- 호출부가 컴파일 오류로 다 드러난다. Player 생성자는 공통 값만(링크·세션·id·존·좌표·`ClassSpec`), 칸은 콘텐츠 파일의 `Init` 이 `AddModel` 로 **TryAddUnit 전에** 채운다.
  콘텐츠 파일(`PlayerMail`·`PlayerCurrency`·`PlayerBag`·`PlayerLevel`·`PlayerLoot`, 전부 static·상태 없음)이 그 콘텐츠의 일을 다 가진다:
  `Register`(C2Z 패킷)·`Init`(W2ZEnterZone 에서 자기 필드만)·`HasTickWork`/`Tick`·`Rollback`(자기 태스크 역연산, 모르는 세부 종류는 로그)·`OutSnapshot`. 있는 것만 둔다.
  부르는 자리는 `PlayerContents.cpp` 하나다(콘텐츠 함수를 이름으로 차례 호출, Rollback 은 `Common::CategoryOf` switch). 입장(`ZoneProcessor`)·틱·`Player::RollbackUoW`·스냅샷·`PlayerStreamHandler::Init` 은 그 함수 하나만 부른다.
  틱은 **한 틱에 작업 단위 하나**(할 일이 없으면 열지 않음, 지금 틱이 있는 콘텐츠는 우편뿐). **콘텐츠 추가 = 콘텐츠 파일 + `PlayerContents.cpp`의 해당 함수에 한 줄씩**
  (모델이 있으면 `EPlayerModel` 한 줄 + 모델에 `kSlot` 한 줄 + 모델 목록 `static_assert(IsEachSlotCoveredOnce<EPlayerModel, ...>())`(`PlayerContents.cpp`, 칸이 겹치거나 빠지면 컴파일 오류) 한 줄, 테스트 도우미 `Tests/TestPlayer.h`의 `MakePlayer`·`CountEmptyModels` 한 줄씩). 콘텐츠 파일은 모델과 1:1 이 아니어도 되고 비슷한 것끼리 묶어도 된다.
- **룻과 가방**(2026-12-03): 몬스터가 죽으면(`CombatResolver::Resolve`) `Zone/LootSpawner`(TICK)가 그 자리에 골드 룻 하나와
  몬스터 줄의 확률(`monsters.csv` `drop_chance`, 기본 30)로 아이템 룻 하나(`drop_pick` = item 이면 `drop_item`, random 이면 `items.csv` 재료(material) 중 하나, `LootSpawner::RandomPool`)를 `Loot` 유닛(`EUnitKind::Loot`, 칸 `LootComponent`, variant 0 = 골드(`Common::kNoItem`) / 그 밖 = `items.csv` 아이템 번호(255 까지))으로
  떨어뜨리고 30초 뒤 치운다. 줍기는 `C2ZPickup` → `PlayerLoot`(BASIC): 거리(`kPickupRange`) → 룻 칸 쓰기 잠금 안에서
  `IsTaken` 확인 → 지갑(골드) 또는 가방(아이템)에 넣기 → 성공했을 때만 `MarkTaken`, 작업 단위가 커밋된 뒤 `TryRemoveUnit`(롤백되면 `OnRolledBack`이 표시를 풀어 룻이 남는다). 시간 초과도 같은 잠금으로
  표시하므로 한 명만 이긴다. 가방은 `Player/BagModel`(BASIC 전용, 잠금 없음, 칸 `kMaxBagSlots`, 묶음 `zone.cfg` `bag.max_stack`): **itemId(RUID)는
  묶음이 처음 생길 때만** 발급(`ItemAdd` 태스크), 같은 종류는 개수만 바뀐다(`ItemCount` 태스크, 같은 묶음 `ItemInfo`의 새·이전 값). World `ItemCache` →
  `usp_items_upsert`(`Src/Server/Sql/items.sql`), 로그인 적재 `usp_players_load`의 ③ 집합, 입장 패킷 `W2ZEnterZone::items`.
  결과는 `Z2CTaskResult`로 클라이언트에 가고, 클라이언트는 태스크를 그대로 적용해 골드·가방을 표시한다(`Net/BagState.cs`, 클라이언트·StressBot 공용).
  묶음을 다 팔거나 먹으면 `ItemDel`(0x0303, New = `kEmpty`) 태스크로 지운다 → World `ItemCache` → `usp_items_delete`(소프트 삭제 `items.delete_ut`, 적재 ③은 `delete_ut = 0`만).
- **NPC 상점·물약·MP**(2026-12-10, `Docs/npc-shop.html`): 아이템은 `items.csv`(id 1~3 재료, 4 HP 물약, 5 MP 물약, 사는 값 > 파는 값), NPC 는 `npcs.csv`(마을 상점 주인 1 + 마을 사람, 서버 유닛이 아니다 -- 서버는 상점 거리만 재고 마을 사람 걷기는 클라이언트 연출), 품목은 `npc_shop_items.csv`. 역할·상수는 `npc.yml`(`kNpcShopRange` 8, `kMaxShopBuyCount` 99).
  사기 `C2ZNpcShopBuy` → `PlayerShop::HandleBuy`(BASIC): 존 이동 중·개수·같은 존 상점 NPC·거리·품목 → 작업 단위 하나에 가방 넣기 먼저, 골드 깎기 나중(모자라면 역순 롤백). 팔기 `C2ZNpcShopSell`(거리 안 봄, 패킷에 NPC 없음), 먹기 `C2ZItemUse` → `PlayerBag::HandleItemUse`(물약만, 쓰러지면 `ItemUserDead` + 묶음 롤백). 결과 패킷(`Z2CNpcShopBuyResult`·`SellResult`·`Z2CItemUseResult`)은 `ZoneUnitOfWork::OnFinished`로 `Z2CTaskResult` 뒤에 간다. 오류 코드 404~406, 800~802.
  MP 는 전투 칸(`CombatComponent`)에 HP 와 같이: `classes.csv` `max_mp`·`hp_regen`·`mp_regen`, `skills.csv` `mp_cost`(기본 공격 0), `levels.csv` `mp_pct`. 기술은 쿨다운 다음 MP 를 보고 모자라면 `NotEnoughMp`(8, 쿨다운 안 씀). 자연 회복은 `zone.cfg` `regen.interval_ms`(3000, 쓰러지면 멈춤). 통지 `Z2CMpNotify`(본인만, 순번 `seq` + 보낸 `zoneId`: 받는 쪽은 마지막 입장 존이 아닌 통지와 작은 순번을 버린다), `Z2CHpNotify`(전투 밖 HP 변화, 둘레 Near + 본인을 묶음으로, 고스트로는 안 넘김, 보낸 `zoneId`: 받는 쪽은 내 HP 가 마지막 입장 존이 아니면 버린다). 피격 통지 `Z2CAttackNotify` 도 둘레 묶음이라 같은 이유로 판정한 `zoneId` 를 싣고(`Zone::NotifyAttack` 이 채움) 받는 쪽은 내가 맞은 `targetHp` 에만 같은 거르기를 쓴다(남의 HP 는 그대로, 2026-12-10 7차 리뷰 C1-01). 존 이동 중에는 본인 HP·MP 통지가 막히고, 입장·되돌아온 입장 뒤 `CombatComponent::SendOwnResources`가 지금 값을 한 번 보낸다(HP 도 본인 한 명 묶음: 같은 존으로 되돌아오면 존 번호가 같아 받는 쪽이 못 거르므로, 묶음에 남은 옛 HP 뒤에 나가게). 그래서 입장 HP 는 입장 통지보다 늦게 닿을 수 있어, BotServer 봇은 존을 옮긴 뒤 새 존의 내 HP 를 받기 전엔 쉬기를 새로 정하지 않는다(`BotAgent` `_isHpKnown` → `BotBrain::Context::isHpKnown`, 2026-12-10 5차 리뷰 C1-01). 물약 HP·MP 는 DB 값이 아니라 커밋 직전 실패에도 되돌리지 않는다(레벨 업 최대 HP 와 같다). 그래서 찬 HP·MP 통지는 결과 코드와 관계없이 나간다(`PlayerBag` 의 OnFinished, 통지가 던져도 결과는 나간다). MP 는 결과 앞에 닿지만 HP 는 묶음이라 결과 뒤에 닿을 수 있다 -- 본인 HP 만 바로 보내면 묶음에 남은 피격 통지를 앞질러 물약 전 값이 남는다.
  클라이언트: 상점 주인 클릭 → 걸어가 상점 창(`Game/HudShop.cs`, 사기·팔기 탭), 퀵슬롯 5/6 물약(C1), 가방 물약 칸 클릭, 상태 창 HP·MP 막대, `--shop-demo`. 봇(BotServer·StressBot)은 MP 모자란 기술을 건너뛴다(아래 "봇 기술 고르기", 행동 트리에 상점 가지 없음).
- **사냥터 몰이**(2026-12-06, `Docs/farming.html`): 두 직업 키 4 = 반사 처치(skills.csv `self` 모양 + `effect`·`duration_ms` 열, 15초 켜짐/30초 쿨다운). 켜져 있으면 이 존(Local) 몬스터 타격은 0으로 막고 때린 몬스터가 죽는다(PvP·경계 너머 Incoming 제외, 켜짐은 `Z2CSkillNotify` EffectStart).
  처치 즉시 지급(`zone.cfg` `loot.kill_grant` = all 기본·reflect·off): 룻은 그대로 떨어지고 TICK이 `EZoneMsg::KillLoot`로 처치자 BASIC에 넘겨 줍기와 같은 `PlayerLoot::TakeLoot`로 룻 하나마다 작업 단위 하나(요청 번호 0, 뒤 룻 예외가 앞 룻을 되돌리지 않게), 가방이 차면 바닥에 남는다. 처치자가 다른 존이거나 모은 뒤 나갔다 다시 들어왔으면(메시지의 처치자 객체와 다름) 바닥. 쓰러진 사람은 반사하지 않는다(생존·반사를 `GetReflectView` 한 잠금으로). classes.csv `basic_skills`(기본 공격)에 self 기술은 로드 오류. 몰이 사냥터는 학살 숲(존 5, 쥐인간, 처치마다 골드 + 무작위 아이템). 2026-12-16 사냥터를 작은 무리(한 종류 2~3마리, 중심 간격 56)로 고르게 펴면서 학살 숲도 77마리·기본 시체·부활이 되었다(예전 704마리·부활·시체 0은 쓰러짐이 되풀이돼 전투 판정이 안 보였다) -- 몰이 밀도는 `zone.cfg` `spawn.scale`(원 줄 마리 수 배수, 9면 693마리)로 켠다. StressBot 은 `--home-zone=5 --cross=0`으로 그 안만 돈다.
- **설정으로 뺀 상한**(2026-12-06): 하드코딩 상수였던 값은 설정·데이터가 원본이다. Zone `zone.cfg`: `move.max_step`(이동 한 번 거리)·`mail.max_count`·`mail.duration_min_sec`/`duration_max_sec`·`bag.max_stack`(묶음 개수)·`spawn.scale`(몬스터 배수)·`regen.interval_ms`(HP·MP 자연 회복 박자, 0 = 끔)·`chat.rate_per_sec`/`chat.burst`(사람마다 채팅 토큰, 기본 초당 2·몰아서 5, 넘으면 버리고 버리기가 시작될 때 Warning 한 줄, `Player::TakeChatToken`). 상한 묶음은 `App/ZoneDef.h` `ZoneLimits`(기본값은 여기에만, 옮기기 전 상수와 같다 -- `CodeGenSnapshotTest`)이고 `ZoneConfig::limits` → `Zone::SetLimits` → 핸들러가 `context.zone.GetLimits()`에서 꺼내 모델 함수에 인자로 준다(`MailModel::AddMail(info, maxCount, uow)`·`BagModel::AddItem(type, count, maxStack, uow)`). World `world.cfg`: `db.max_attempts`(DbProcessor 생성자)·`login.max_name_bytes`/`max_name_chars`/`max_password_bytes`(`App/WorldConfig.h` `LoginLimits` → LoginProcessor 생성자, 글자 수는 DB 컬럼 NVARCHAR(32) 때문에 32가 상한). 존마다 몬스터 상한은 `zones.csv` `max_monsters`(서버만). 우편 제목·본문 바이트는 `info.yml` MailInfo 의 문자열 `max`(→ `Common::MailInfo::kMaxTitleBytes`·`kMaxBodyBytes`, C# `Packets.MailInfo.MaxTitleBytes`). 설정 정수는 `ConfigFile::GetInt64(키, 기본, 최소, 최대)`로 읽는다(범위 밖은 기동 멈춤).
- **경험치·레벨**(2026-12-06, `Docs/levels.html`): 수치는 `Shared/Data/levels.csv`(레벨마다 exp_to_next·hp_pct·attack_pct, 직업 공통 백분율, 마지막 줄만 exp_to_next 0 = 최대, 서버 `Data/LevelTable`·클라이언트·봇 `Net/LevelTable.cs`), 몬스터 경험치는 `monsters.csv` `exp`. 처치 즉시 지급과 같은 `EZoneMsg::KillLoot`에 `exp`를 실어(룻 설정과 무관, Local 처치자만) 처치자 BASIC이 객체 확인 뒤 `PlayerLevel::GrantKillExp`로 룻보다 먼저 작업 단위 하나(`LevelUpdate` 0x0401) → World `LevelCache` → `usp_players_level_update`.
  `LevelModel`은 BASIC 전용(잠금 없음), 둘레에 보이는 레벨·최대 HP는 전투 칸 사본(`PlayerLevel::ApplyLevelStats` → `CombatComponent::ApplyLevel` 한 줄). 레벨 업: 살아 있으면 새 최대 HP로 가득, 쓰러져 있으면 0 그대로, 최대 레벨은 exp 0에서 멈춤, 공격 백분율은 플레이어 기술 피해에만. 패킷: `W2CLogin`·`W2ZEnterZone`·`Z2CPlayerSnapshot`에 `LevelInfo`, `UnitAppearInfo` 끝 `level`(당시 27바이트, 지금은 봇 종류·상태가 붙어 29바이트), `Z2CLevelUpNotify`(1015, NotifyVisible).
- **프레임과 본문 상한**(2026-12-07 사용자 결정): 헤더는 6바이트 `[bodySize:uint32][id:uint16]`(pack 1, LE, `Core::PacketHeader`, C# `Packets.HeaderSize`·`PacketFrame`).
  본문 상한은 연결마다 방향별이다: Core 는 `Core::PacketLimits{maxReceiveBody, maxSendBody}`를 `Service::AddListener/AddConnector`에서 받아 그 포트·링크의 세션에 준다(상대가 누구인지 모른다).
  받기는 헤더만 보고 넘으면 끊고(`PacketBuffer` 예외), 보내기는 넘으면 버리고 Error 로그(`BuildFrame`·`Session::SendFrames`의 `IsFramedWithinLimit`).
  예외로 작업 단위(`ZoneUnitOfWork`)는 버리지 않는다: 성공 판정 앞에서 World 스트림·클라이언트 결과 프레임을 그 링크 상한으로 만들어(`MakeCommitBytes`·`Core::AppendFrame`) 넘으면 `TaskWriteFailed`로 롤백한다.
  값: 클라이언트 → Gateway 64KB(`gateway.cfg` `packet.max_client_body_bytes`), 그 밖 전부(서버끼리 양방향·Gateway → 클라이언트·클라이언트 받기) 1MB(`packet.max_body_bytes`, gateway·world·zone.cfg).
  설정 최소 = `limit.yml` 상수(CodeGen·콘텐츠가 컴파일 시간에 그 값으로 예산을 계산하므로 설정은 올릴 수만 있다), 최대 64MB(`Common::kMaxConfigBodyBytes`). 콘텐츠 바이트 예산(입장·스냅샷 우편 자르기, `kMaxMailTasksPerUnitOfWork`)은 설정값이 아니라 `Common::kMaxFrameBodyBytes`를 쓴다.
  클라이언트·봇 받기 버퍼(`FrameReader`)는 16KB 로 시작해 기다리는 프레임 크기로 한 번에 자라고(조각으로 와도 한 번), 256KB 를 넘게 자랐을 때만
  버퍼가 다 비면(남은 바이트 0) 16KB 로 돌아간다 -- 256KB 이하로 자란 버퍼는 연결이 끝날 때까지 그대로다.
  서버 받기 버퍼(`Core::PacketBuffer`)도 같은 모양이고 기준만 64KB 다: 작은 프레임이 쌓일 때는 두 배씩, 받은 조각으로도 다 오지 않는 프레임이 있으면
  그 프레임 끝까지(앞에 쌓인 프레임 포함) + 조각 최대(`PacketBuffer::kMaxChunkBytes` 4096 = `Session` 이 한 번에 받는 크기)로 한 번에 자라고(조각 크기가 섞여도 1MB 프레임에 한 번),
  64KB 를 넘게 자랐으면 다 비었을 때 빈 버퍼로 돌아간다(`PacketBufferTest`).
  연결 하나의 최악은 헤더 6 + 받기 상한 + 4096 이다(전제: 조각 4096 이하, 다음 Append 전에 TryExtract 로 다 꺼낸다 -- `Session` 이 닫히지 않은 동안 그렇게 쓰고, 닫기로 한 뒤에는 남은 바이트를 꺼내지 않지만 Append 자체를 하지 않아 전제가 깨지지 않는다. 클라이언트 포트 69638바이트 약 68KB, 서버끼리 1MB 링크 1052678바이트, `WorstCaseCapacityIsTheLimitPlusOneChunk`).
  상한 안의 길이를 말하는 헤더만으로 그 크기를 잡을 수 있고, 버퍼를 비우지 않는(다음 프레임 1바이트를 남기는) 연결은 놓지 않는다 -- 완전한 프레임을 하나도 보내지 않는 연결은 아래 "KeepAlive"의 시간 초과(접속 뒤 첫 패킷 Gateway 5초, 그 뒤 로그인 전·뒤 World 13초)가 끊지만, 시간 초과 안에 패킷을 계속 보내며 버퍼를 비우지 않는 연결은 여전히 놓지 않는다.
- **Gateway 금지 패킷 = 즉시 끊기 + Warning 로그**(2026-12-07 사용자 결정): 클라이언트가 보낼 수 없는 id(`Common::IsClientPacket` 거짓 = 클라이언트 → 서버 대역 C2Z [1, 999]·C2W [2000, 2999] 밖, 서버 → 클라이언트 대역 Z2C·W2C 도 금지)를 받으면 버리지 않고 `Session::Close`로 바로 끊고 Warning(세션·패킷 id·본문 크기·원격 주소)을 남긴다(`C2GHandler::OnPacket`). 끊김은 평소 길(`OnClosed` → World 에 `G2WClientDisconnected`)이다. 처리기에서 `Close` 하면 `Session::OnRecv` 가 같은 수신 조각의 남은 프레임을 더 꺼내지 않고 다음 수신도 걸지 않는다(금지 패킷 뒤에 붙여 보낸 패킷도 World 로 안 감, 모든 서버 공통 Core 동작, `NetworkTests` `CloseInsideHandlerStopsTheRestOfTheSameChunk`·`CloseInsideHandlerDoesNotPostTheNextReceive`). World 도 Gateway 링크로 온 패킷ID 를 같은 판정으로 버린다. World·Zone 의 상태별 처리는 그대로다.
- **KeepAlive = 시간 초과 판단은 World, Gateway 는 소켓만 닫는다**(2026-12-08): 정리 경로를 새로 만들지 않는다.
  - **첫 패킷 뒤는 로그인 전·뒤(로비·존 안) 모두 World 가 판단한다**(2026-12-08 리뷰 C1-01). 시각은 접속(`G2WClientConnected`, `PlayerInfo` 생성자)에서 시작하고, 클라이언트 패킷(C2W·C2Z 무엇이든)마다 그 사람 레인(BASIC)이 `PlayerInfo::TouchReceive`(② 원자값), 로그인의 결말에서 한 번씩 다시 센다(실패 응답 `LoginProcessor::OnLoginFailure`, 인증 확정 직전 `OnPlayerLoaded` -- **인증 플래그보다 먼저** 써서 플래그를 본 TIMER 가 새 시각도 보게 한다, 리뷰 C1-02). TIMER 레인이 `keepalive.check_interval_ms`(1초)마다 전원을 훑어(`TimerProcessor::OnKeepAliveTick`, 기존 스레드풀 타이머, 새 스레드 없음, 인증 플래그를 먼저 읽는다) `KeepAlivePolicy::IsExpired`(떠나는 중 아님·끊기 요청 전·마지막 수신이 `keepalive.timeout_ms`(13초) 이상 전)인 사람을 **클라이언트 패킷과 같은 두 단계로** 그 사람의 주인 레인에 넘기고(`KeepAliveCandidate` → Gateway 단계 레인(owner = Gateway 세션 id) → `KeepAliveExpired` → 로그인 전 clientSessionId·뒤 playerId, 본문 `owner`·`isBeforeLogin` -- 이미 받아 Gateway 단계 레인에 줄 선 그 사람의 패킷을 후보가 앞지르지 않게, 2차 리뷰 C1-02), 레인이 **고를 때의 접속(clientSessionId)으로 사람을 찾아**(playerId 색인으로 찾으면 같은 계정 재로그인 뒤 남은 옛 접속을 못 끊는다, 2차 리뷰 C1-01) 같은 판정을 다시 본 뒤(로그인 전이면 인증됨·로그인 DB 왕복 중 `isLoginInProgress` 도 거름, 뒤면 그 접속의 playerId 가 레인 주인과 같은지) Gateway 에 `W2GDisconnectClient`(5002) + Warning(SilentMs·BeforeLogin). 한 번만 보내고 다시 후보로도 넣지 않는다(② `IsDisconnectRequested`, 리뷰 C1-04). 로비 ping 만 계속 보내며 로그인하지 않는 연결은 끊지 않는다(직업 고르기 화면과 구별하지 않는다).
  - **Gateway 는 지시받은 세션을 `Session::Close` 할 뿐이다**(`W2GHandler::HandleDisconnectClient`, 로그 문구는 이유 중립 "World 의 끊기 지시(이유는 World 로그)" -- 무패킷 시간 초과와 같은 계정 새 로그인이 같은 지시라 같은 ClientSessionId 의 World 로그로 가린다, 5차 리뷰 C1-03). 그 뒤는 평소 끊김(`OnClosed` → `G2WClientDisconnected` → World 두 단계 퇴장 → Zone `W2ZLeaveZone`)이다.
  - **Gateway 가 직접 보는 것은 접속 직후 첫 패킷 하나뿐이다**: `client.login_timeout_ms`(5초) 안에 첫 패킷이 없으면 Warning 후 닫는다(`C2GHandler::CloseLoginTimeouts`, `client.login_check_interval_ms` 500ms 반복 타이머 `StartLoginTimeoutTimer`). 첫 패킷이 오면 표에서 빠지고 그 뒤는 World 몫이다. 표(전역 잠금)는 연결마다 첫 패킷에서 한 번만 본다(`Core::Session::TryMarkFirstPacket`, 2차 리뷰 C1-06) -- 그 뒤 패킷은 잠그지 않는다. 그 밖의 무패킷 시간 초과는 Gateway 에 두지 않는다.
  - **ping**: 클라이언트·StressBot 이 `C2WPing`(2002, 필드 없음)을 로비 3초·존 안 5초마다 보낸다(`Net/PingTimer.cs`, `Main`·`Bot`, 주기 원본 `Shared/Schema/ping.yml` → `Common::kLobbyPingIntervalMs`·`kZonePingIntervalMs`, C# `Packets.*`). World 는 시각만 갱신하고 Zone 으로 넘기지도 응답하지도 않는다 -- RTT 는 이미 존 안 `C2ZEcho` → `Z2CEcho`가 잰다. 봇 `--idle=N`(앞 N명은 ping 만), `--no-ping`(시간 초과 확인용).
  - **TCP keepalive**: Gateway 가 받는 클라이언트 소켓에 `client.tcp_keepalive_idle_ms`(60초) 뒤 `client.tcp_keepalive_interval_ms`(5초) 간격(`Core::TcpKeepAlive` → `Service::AddListener` → `Listener::OnAccept` → `TrySetKeepAlive`, `SIO_KEEPALIVE_VALS` 는 `WinsockExtensions.cpp` 안에만). 0 이면 끈다. 탐침 횟수는 `SIO_KEEPALIVE_VALS` 로 정하지 못한다: MS 문서는 Vista 이후 10회 고정이라 적고, Windows 10 1703 부터는 `TCP_KEEPCNT` 로 바꿀 수 있지만 바꾸지 않는다(이 PC Windows 11 에서 설정 뒤 `getsockopt(TCP_KEEPCNT)` = 10, 2026-12-08). 그래서 응답 없는 연결을 OS 가 끊는 것은 idle + interval x 10 = 기본 약 110초 뒤다(계산값, 실제 끊김 시각은 재지 않음). 앱 수준 시간 초과(World 13초)가 먼저 걸리므로 이것은 마지막 그물이다.
  - 값은 모두 설정이다(`world.cfg` `keepalive.*`, `gateway.cfg` `client.*`, 기본값은 `WorldConfig.h`·`GatewayConfig.h`). 시간 초과는 0(끔)이거나 ping 주기에서 셈한 최소 이상이다(리뷰 C1-03): `client.login_timeout_ms` ≥ 로비 주기 + 1초(`kMinLoginTimeout` 4초), `keepalive.timeout_ms` ≥ 존 주기 x 2 + 1초(`kMinKeepAliveTimeout` 11초 -- ping 하나가 빠지고 다음 것이 조금 늦어도 `>=` 판정에 걸리지 않게, 2차 리뷰 C1-03. 기본 13초는 존 ping 한 번 빠져도 남고 두 번이면 끊긴다), 검사 주기 ≤ 시간 초과. 어기면 기동을 멈춘다.
  - 테스트: KeepAlive 는 핵심 범위 밖이라 서버 콘텐츠 테스트에서 뺐다(2026-12-10 정리). Core 쪽 NetworkTests `TcpKeepAliveTest` 만 남았다. 하네스 `WorldFlowHarness` 의 가짜 시계(`AdvanceClock`·`RunKeepAliveCheck`)는 남아 있다.
  - 재접속 대기 상태는 없다: 끊기면 World 가 바로 퇴장을 시작하고, 같은 계정의 새 로그인은 앞 퇴장이 끝날 때까지 `LoginPreviousSessionClosing`(306)으로 거절된다.
  - **306 은 클라이언트·StressBot 이 자동으로 다시 보낸다**(2026-12-08 5차 리뷰 C1-01): 0.5초 뒤 **같은 연결로** `C2WLogin` 을 다시 보내고(`Net/LoginRetry.cs` -- `LoginScreen`·`Bot` 공용, 자동 로그인 포함), 10번·첫 306 부터 10초를 넘으면 지금처럼 실패로 처리한다(클라이언트는 연결을 닫고 로그인 화면, 봇은 연결을 닫고 끊김 이유 `login error N`, 다른 로그인 오류도 같다). 같은 연결이어도 되는 이유: 실패 응답(`OnLoginFailure`)이 `isLoginInProgress` 를 내리고 인증 전이라 `LoginAlreadyAuthenticated` 에 걸리지 않는다. 봇 집계 `loginRetries`. 그래서 같은 `--prefix` 로 봇을 겹쳐 돌리면 뒤 실행이 앞 실행 봇들을 밀어내고 들어간다(앞 실행은 drop).
  - **같은 계정의 두 접속은 함께 살지 않는다**(2026-12-08 4차 리뷰 C1-01): 새 로그인이 표에 남은 같은 계정의 접속을 만나면(적재 전 `LoadPlayerContent`, 동시 로그인은 인증 확정 직전 `OnPlayerLoaded` -- playerId DB 레인이라 같은 계정끼리 줄 선다) 그 접속이 떠나는 중·끊기 요청 뒤가 아니면 Gateway 에 `W2GDisconnectClient` 를 한 번 보내고(② `TryMarkDisconnectRequested` -- 표시를 세우는 exchange 의 결과로 정해, 무패킷 시간 초과(그 사람 BASIC 레인)와 겹쳐도 이긴 쪽 하나만 보낸다, 5차 리뷰 C1-02) 새 로그인은 306 으로 거절한다(`LoginProcessor::TryRefusePreviousConnection`). 옛 접속은 평소 두 단계 퇴장을 타고, 끝난 뒤 다시 하면(위 자동 재시도) 들어간다. **동시 로그인은 양쪽이 한 번씩 실패한다**: 먼저 인증된 쪽은 성공(0)을 받은 직후 끊기고, 뒤에 온 쪽은 306 뒤 재시도로 들어간다(존에는 입장 다음 퇴장). `PlayerManager::CompleteAuth` 도 다른 접속이 그 playerId 로 색인돼 있으면 덮어쓰지 않는다(`PlayerIdTaken` -> Error + 306, 정상 흐름에선 위 검사가 먼저 거른다, 5차 리뷰 C1-04). 이유: 존은 playerId 하나에 Player 하나라 둘이 같은 존에 들면 새 접속의 입장을 "되돌아온 같은 사람"으로 보고 옛 접속의 Player 를 그대로 쓰고(통지가 옛 접속으로 간다) 옛 접속의 퇴장이 그 Player 를 지운다(존은 이 전제를 스스로 지키지 않는다). World 캐시도 한 계정에 둘이 생긴다.
- **패킷 규칙**(2026-12-03 사용자 결정, 예외 없이 일관되게): `Core::ByteWriter`/`ByteReader`(`Core/Src/Packet`, 형식은 `ByteTraits.h` 맨 위).
  - 콘텐츠 패킷과 데이터(`MailInfo` 등)는 **전부** `SERIALIZE_FIELDS(a, b)`로 필드를 적는다. 손 `Serialize()`, `#pragma pack` memcpy는 없다.
    `Common::ToBytes`/`TryFromBytes`가 읽고 쓴다(매크로가 없으면 빌드 에러).
  - **패킷은 읽고 쓰기만 한다.** Reader는 형식(모자란 바이트, 거짓 개수)만 보고 `std::string`은 바이트 그대로 담는다.
    UTF-8·길이 검사, 바이트 예산으로 잘라 싣기 같은 판단은 서버 코드가 한다(오류 통로가 없는 채팅은 로그 후 버린다).
  - 패킷에 `Set()`을 두지 않는다. 만들 때는 지정 초기화(`Common::W2CLogin{.errorCode = ..., .playerId = ...}`).
  - 콘텐츠 패킷 필드에 세션 ID를 두지 않는다. 클라이언트가 받는 패킷은 `playerId`로 누구인지 가린다.
  - 전송 계층(`PacketHeader`, `RelayEnvelope.h`의 봉투)만 다르다: 봉투 필드 뒤의 안쪽 패킷은 길이 없이 "남은 전부"이고
    (헤더에 길이가 있다), 중계 서버는 해석·복사하지 않고 넘긴다. 받는 쪽 봉투 구조체만 `TryParse()`를 가진다.
  - **클라이언트행 시야 통지는 Gateway 별 묶음이다**(2026-12-08, `Docs/client-bundle.html`): Zone BROADCAST 가 대상의 `ClientRoute{gatewayLinkId, clientSessionId}`(입장 패킷 `W2ZEnterZone.gatewayLinkId` = World 쪽 Gateway 링크 세션 id)로 묶어 틱 끝에 `Z2WClientBundle`(`[gatewayLinkId][count][기록...]`, 상한 넘으면 나눔, `ClientBundler`), World 는 앞 8바이트만 보고 `W2GClientBundle` 로 넘기고, Gateway 가 기록마다 알맹이를 보낸다(`RelayEnvelope.h` `ClientBundleFrame`·`TryForEachClientBundleRecord`). World 는 낱개 `Z2WRelay` 도 존 링크 레인에서 바로 넘긴다 -- 묶음과 같은 레인이어야 입장 통지(낱개)를 출현(묶음)이 앞지르지 않는다.
  - **Gateway -> World 는 감싸지 않는다**(2026-12-08 사용자 결정, 옛 `G2WRelay` 4003 폐기): 모든 패킷이 `[헤더: 크기·패킷ID 그대로][clientSessionId u64][패킷 데이터]`다
    (`Common::PrependClientSession`·`SplitClientSession`·`SendForClient`, 접속·끊김 알림도 같은 모양, 패킷 데이터 없음). 이 링크로는 한 클라이언트의 일만 가서 바깥 패킷ID 가 필요 없다.
    World 는 링크 레인(`OnRecvStream`)에서 앞 8바이트로 주인을 정하고, 사람 레인(`HandleFromClient`)이 헤더 패킷ID 대역으로 가른다(G2W → 접속·끊김, C2W → 로그인, C2Z → 존).
  - 그 밖의 서버끼리 사람 단위 패킷은 링크마다 봉투 하나에 싣는다: W2Z는
    `W2ZPlayerStream`, Z2W는 `Z2WPlayerStream`(playerId + 세션). 누구 것인지는 봉투가 말하고, 핸들러는 그 값을 문맥
    구조체로 받는다(`PacketDispatcher<PacketId, TContext>`). 안쪽 패킷 본문에는 playerId·세션을 다시 싣지 않는다.
  - 콘텐츠 패킷은 `Shared/Schema/*.yml`에서 C++·C#을 같이 만든다(위 "CodeGen 2단계"). 형식을 바꾸면 yml → codegen → `PacketFormatTest`의 손 크기·생성 바이트 테스트가 같이 바뀐다.
  - **UnitOfWork 태스크 본문은 모든 종류가 한 모양**(2026-12-06 사용자 결정): `task.yml` 값마다 적은 `payload` 구조체(info.yml)의 New + Prev. Core 가 모양을 정하고(`Core::PairedTask<값, 종류>`, 값은 SERIALIZE_FIELDS 구조체만)
    생성기가 `Gen/Task.h`에 `<이름>Task` 별칭(`MailAddTask`·`CurrencyUpdateTask` 등)을 만든다. 기록은 `UnitOfWork::AddTask<타입>(next, prev)` 하나뿐(곁가지 값 자리 없음, 식별자도 값 구조체 안),
    쓰기는 `PairedTask::Write`(`Common::MakeTaskRecord`), 읽기는 `Common::ReadTask<타입>`(종류 불일치·모자람·남는 바이트는 실패, C# `TaskKinds.TryRead<이름>`). 없던 쪽(추가의 Prev, 삭제의 New)은 `T::kEmpty`(C# `Packets.T.Empty`, IsValid(`cppValidBy`)가 있는 payload 구조체에만 생성 -- LevelInfo·CurrencyInfo 는 없음).
    태스크 종류 추가 = task.yml 값(그 카테고리의 `range` 안) + payload → codegen → 콘텐츠 파일 Rollback·World 캐시 Verify/Apply/DescribeForLog.
  - **World Verify 거절은 버그 신호다**(2026-12-07 사용자 결정, 리뷰 C1-02): 일어나면 안 되는 일이라 Error 로그(`PlayerInfo::IsUnitOfWorkValid`, Reason + Mismatch 면 태스크 New·Prev·캐시 값)만 남기고, 나오면 원인을 추적한다(재시도·보정으로 덮지 않는다).
- **오프라인 모드·BotServer·개발 봇**(2026-12-09, `Docs/offline-mode.html`): 유저가 경로(F5, 1~32개)를 찍고 F6 으로 `C2WOfflineStart`(경로 + 공격 기술)를 보내면 World 가 검사 뒤 1회용 토큰(`BotToken`, OS 난수 128비트 `Core::SecureRandom64`, `offline.ticket_ttl_ms` 30초, 쓰지 않은 토큰이 있으면 다시 시작은 705 `OfflineAlreadyStarted`)을 만들어 BotServer 링크(`ports.bot` 9300)로만 `W2BOfflineStart` 를 보내고, 유저 클라이언트는 수락을 받으면 접속을 닫는다.
  - BotServer(`Src/Server/BotServer`, C++ 새 실행 파일, 설정 `bot.cfg`): 틱 스레드 하나(50ms)에서 `BotManager::Tick`, 봇 하나 = `BotAgent`(Gateway 접속 하나, 받은 것은 상자에 쌓고 틱이 비운다, 접속은 `Core::Service::Connect`). 판단은 `BotBrain` 행동 트리(`Core/Src/Ai/BehaviorTree.h`, 몬스터 AI 와 같은 틀): 죽음 → 쉬기 → 줍기 → 사냥 → 이동, 가지 순서 = `EBotState` 값 순서(`Shared/Schema/bot.yml`). 데이터는 ZoneServer `GameData` 를 include 하지 않고 `Shared/Data/*.csv` 를 `Core::CsvFile` 로 직접 읽는다(`Data/BotGameData`, 서버끼리 include 금지). World 링크는 끊기면 1초마다 다시 붙는다(Core 서버 연결은 맺은 뒤 끊기면 다시 잇지 않음). World 는 살아 있는 BotServer 링크가 있으면 9300 의 새 연결을 Warning 후 닫는다(먼저 온 쪽을 지킴, `BotRegistry::TryTakeLink`, 2026-12-09 2차 리뷰 C1-01, 링크 인증은 없고 루프백 bind 가 전제). 틱은 타이머 콜백에서 바로 돈다(타이머는 박자만이라는 규칙의 예외, `BotApp::OnTick` 주석).
  - 오프라인 봇: `C2WOfflineLogin{playerId, 토큰}` 으로 들어온다. World 는 받을 때 `PeekTicket` 으로 보기만 하고 `OnPlayerLoaded` 의 인증 확정 직전에 `TryConsumeTicket`(306 으로 돌아간 시도가 같은 토큰으로 다시 오게). 토큰 없는 로그인이 인증을 확정하면 그 playerId 의 남은 토큰을 지운다(유저가 봇보다 먼저 오면 봇이 유저를 밀어내지 않게). 시작 지시를 보내지 못하면(`Session::TrySendPacket` false) 토큰을 지우고 701. 306 이면 0.5초 뒤 다시, 그 밖의 거절·끊김이면 그만두고 다시 붙지 않는다. 유저가 다시 로그인하면 같은 계정 규칙으로 봇이 밀려난다. `offline.max_bots`(200)를 넘으면 BotServer 가 Warning 후 버린다(World 는 모른다). 같은 playerId 의 시작이 다시 오면 BotServer 는 앞 봇을 정리하고 새 봇을 연다(한 사람 한 자리, 2026-12-09 리뷰 C1-03).
  - 개발 봇(`dev_bots.*`, 기본 0 = 끔, `start-servers.ps1 -DevBots N`): 계정 `prefix_1`~`prefix_N`, 일반 `C2WLogin`(307 이면 직업을 실어 다시, 306 이면 다시), 끊기면 `reconnect_ms` 뒤 다시 붙고 로그인 중인 수는 `max_logging_in` 까지. 경로(`path`)를 비우면 월드 전체(`BotGameData::WorldBox`)에서 무작위 지점을 고른다(입장 존 = 마을의 몬스터는 사냥하지 않는 허수아비뿐이다). BotServer(`BotGameData::IsDummyMonster`)·StressBot(`Bot.IgnoredMonsterTemplates`)은 `ai` 가 dummy 인 몬스터를 사냥하지 않는다. **World 는 BotServer 링크가 `B2WDevBotRegister{이름, 확인 값}` 으로 알린 이름이고, 같은 접속이 로그인 앞에 `C2WDevBotProof`(2005)로 그 값을 보였을 때만 Dev 로 표시한다**(`BotRegistry::IsDevBot`, 링크가 끊기면 잊는다, 2026-12-09 리뷰 C1-01) -- 사람이 그 이름 계정으로 로그인해도 값을 모르니 Dev 가 아니다. 값은 BotServer 가 계정마다 OS 난수로 만든다. 그 이름 계정이 남의 것이면(301) 그 자리는 Error 후 다시 붙지 않는다. 이름 알림과 로그인은 다른 길이라, 이름 뒤에 `B2WDevBotRegisterDone` 을 보내고 World 의 답 `W2BDevBotRegistered` 를 받은 뒤에 붙는다(시간을 기다리는 것은 순서를 보장하지 않는다, 2026-12-09 4차 리뷰 C1-02). `connect_interval_ms` 는 개발 봇 접속 사이 간격일 뿐이다.
  - **봇 기술 고르기**(2026-12-17 D): BotServer(`BotBrain::PickSkill`)와 StressBot(`Net/SkillTracking.cs` `SkillPicker`, 클라이언트와 공용 코드)이 같은 규칙으로 직업 기술(`basic_skills` + `skills`)을 섞어 쓴다. ① 자기 효과 기술(반사 처치 7·점멸 25, 피해 없음)·쿨다운 중·MP 모자람·막 걸었으면(150ms) 시전 기술은 뺀다 ② 대상 0 + 대상 쪽 `aimDir` 로 보냈을 때 닿는 기술만(`SkillSpec::CanReachAimedAt`, C# 과 같은 식, 여유 -0.5 -- 원+대상은 원 중심 거리 둘레일 때만) ③ 기본 공격 연타 한 바퀴(basic_skills 수만큼) 뒤면 퀵슬롯 기술 하나(한 번 쓸 때 피해 = 피해 x 타격 수가 큰 것) ④ 아니면 기본 공격을 연타 순서로(다음 단계부터 한 바퀴, 기사 1 -> 8 -> 9) ⑤ 기본 공격이 닿지 않거나 모두 쿨다운이면 퀵슬롯 기술(다가가 멈추는 거리는 기본 공격 기준이고, 그 밖이어도 직업 기술 중 가장 먼 것이 닿으면 고른다 -- BotServer `Context::skillRange`, StressBot 은 `SkillTable.MaxReach` 안 대상). 퀵슬롯을 늘 먼저 쓰면 MP 가 넉넉한 개발 봇(레벨이 올라 MP 40~60)이 기본 공격을 한 번도 치지 않았다(D 확인). 범위 기술은 대상 0 으로 보낸다(대상을 실으면 서버가 사거리를 다시 재 봇이 본 늦은 위치만큼 OutOfRange). 보낸 뒤 시전 + 마지막 타격(범위 기술) + 100ms 동안 다음 기술을 보내지 않고(StressBot 은 `CastLock(0.1)`, 클라이언트는 여유 0), 시전 중·돌진 Move 통지 전에는 걷지 않는다(돌진은 Move 통지·그 기술 거절 또는 1초 = Zone 보정 기다림 `kCorrectionWait` 까지). BotServer `BotGameData` 는 skills.csv 를 game-data.yml 의 default·empty 대로 읽는다(Zone·C# 보다 엄격하면 BotServer 만 뜨지 않는다). BotServer 도 이제 `Z2CSkillNotify` Move 를 받아 aimAt 을 되보낸다(CastStart·Swing·CastCancel 로 기다림을 맞춘다). StressBot 의 반사 처치는 몰이 부하용으로 따로 먼저 본다(BotServer 는 쓰지 않는다). 오프라인 시작의 `attackSkill` 은 직업 표를 모를 때만 쓴다. 개발 봇 `dev_bots.class` alternate 는 기사·마법사·궁수 차례(이미 있는 계정은 만들 때 직업). 확인: BotServer 10초마다 `봇 기술` 줄(Sent·Hits = 기술 번호:수, Rejects = 이유:수, 줄마다 로그를 비운다 -- stop-servers 가 강제 종료라), StressBot 끝 요약 `기술별 보냄`·`기술별 맞힘`·`공격 거절(이유:수)`.
  - 봇 종류(`EBotKind` None/Offline/Dev)는 World 가 로그인 끝에 정해 `W2ZEnterZone` 에 싣는다. Zone 은 봇 종류가 None 인 접속의 `C2ZBotState` 를 Warning 후 버리고, 바뀔 때만 `Z2CBotStateNotify` 를 NotifyVisible(고스트 포함, `GhostNotifies`)로 보낸다. `UnitAppearInfo` 끝에 봇 종류·상태(29바이트).
  - 클라이언트: 머리 위 "[오프라인] ○○ 중"/"[봇] ○○ 중"(`Net/BotDisplay.cs`), F7 봇 행동 트리 패널(고른 봇, 없으면 가장 가까운 봇, 봇이 없으면 숨김, 서버는 상태 번호만 보낸다), 클릭으로 봇 고르기. 확인용 인자 `--offline-demo`(네 지점을 찍고 오프라인 시작)·`--bot-panel`(패널 켠 채 시작).
  - 데모: `Scripts/demo-offline.ps1 [-DevBots N] [-Headless] [-Seconds 60]` -- 서버 6개 + Client1(지켜보기, `--bot-panel`, 마을과 왼쪽 존 경계 가운데로 `--goto`) + Client2(`--offline-demo`, 그 경계에 걸친 네 지점). 헤드리스면 `.out/demo-offline/<이름>.log` 의 `[client] 요약` 줄(`botStateNotifies`·`offlineBotsSeen`·`devBotsSeen`·`botPanel`)로 본다. 서버는 남긴다(`stop-servers.ps1`).
  - 봇 종류·상태 값의 범위 판정은 생성 함수 `Common::IsKnown(EBotKind)`·`IsKnown(EBotState)`(`bot.yml` `cppValues`, `Gen/Bot.h`) 하나다. 클라이언트 경로 상한은 생성 상수 `Packets.C2WOfflineStart.MaxWaypoints`.
  - 테스트: 오프라인 모드·BotServer·봇 상태는 핵심 범위 밖이라 테스트를 두지 않는다(2026-12-10 정리, `BotServerTests` 실행 파일도 뺐다).
  - 다음 단계: 상점·물약·창고(행동 트리에 가지 추가), World 가 BotServer 의 남은 자리를 알기.
- 클라이언트 자동 확인: `godot --headless --path Src/Client -- --name=bot1 --auto --tour --quit-after=20`, 끝에 `[client] 요약 ...` 한 줄
  (`monstersSeen`·`hits`·`hitsAcross`(경계 너머로 맞힌 수)·`kills`·`rejected=이유:수`·`pickedGold`·`gold`·`bag=종류:개수/묶음수`·`pickupRejected=오류코드:수`·`mp=`·`shop=bought:·sold:·used:`·`shopErrors=` 포함). 상점 확인은 `--shop-demo`(상점 가기 → 물약 사기 → 반사 처치로 MP 쓰기 → 물약 먹기 → 하나 팔기).
  순회 중엔 사거리 안 몬스터를 자동으로 때리고, 25 안의 룻은 주우러 간다(줍기는 거리 안이면 손으로 움직일 때도 저절로).
  부하 중 렌더링 확인은 `--fps-log=N`(N초마다 `[client] fps <엔진 FPS> avg=<그 사이 평균> worstMs=<가장 긴 프레임> players= monsters= loots= t=`, 창 모드로 띄운다).
- 부하 확인: 서버를 띄우고 `dotnet run -c Release --project Tools/StressBot -- --bots=200 --duration=300 --home-zone=5 --cross=0`. `--home-zone=5`는 존 안 목표를 학살 숲에서 고르게 할 뿐이라 `--cross`(기본 0.2) 확률로는 여전히 월드 아무 지점을 고른다 -- 학살 숲 안에만 두려면 `--cross=0`을 같이 준다(2026-12-10 3차 리뷰 C1-03). 봇은 사냥할 몬스터가 없는 마을(존 1)에 들어오므로 `--home-zone`을 빼면 처음에는 사냥이 없고 `--cross`(0.2) 확률로 월드 아무 지점을 골라 다른 존에 넘어간 봇만 사냥해(마을로 다시 갈 수도 있다) 부하가 시간에 따라 바뀐다(봇 20명 측정 30초 처치: 기본 961·1,886·1,109 대 `--home-zone=5` 5,591·5,283, `--cross` 는 둘 다 기본 0.2(`--home-zone=5` 두 번은 측정 30초 동안 학살 숲을 떠난 봇이 없었다), 서버 e690848·봇 8aa57bd, 개발 봇 없이 2026-12-10 3차 리뷰 C1-01, 조건은 4차 리뷰 C1-06. `--home-zone` 은 전원이 그 존 입장 통지를 받은 뒤부터 잰다). 봇마다 로그인 → 돌아다니며
  몬스터 공격·룻 줍기, 5초마다 집계 한 줄. 움직이는 봇이 서버의 자기 이동 확인을 `--stall`(기본 3)초 넘게 못 받으면 `STALL`
  (Echo는 LB 스레드가 바로 돌려줘 레인이 멈춰도 오므로 기준이 아니다). STALL 은 "확인이 끊긴 시간"만 보므로 확인이 늦게라도 계속 오면 잡지 못한다 --
  지연은 `moveAckMs`(보낸 이동 좌표와 같은 좌표의 자기 이동 통지까지, 측정 구간만, 5초 줄과 끝 줄)로 본다(2026-12-10 한계 측정: 몬스터 배수 50 에서 STALL 0 인데 moveAckMs p99 28.8초).
  `--home-zone` 으로 가는 동안(그 존 입장 전)은 몬스터·룻을 쫓지 않는다(가는 길의 학살 숲에 묶여 존 4·6 에 닿지 못했다). 계정은 실행마다 새 접두사라 끝에 찍힌 골드·아이템 합을
  `Tools/StressBot/check-db.ps1 -Prefix <접두사>`의 DB 합과 그대로 비교한다. 끝낼 때는 요청을 멈추고 2초 더 결과를 받은 뒤 끊는다.
- **부하 측정 지표**(2026-12-08, `Docs/perf-metrics.html`): 기본 꺼짐. gateway·world·zone.cfg `intervals.perf_ms`(0 = 끔, 켜면 100~60000 -- `ConfigFile::GetMillisecondsOrOff`)를 주면 그 주기로 `[Perf]` 줄(프로세스·스레드 CPU·문맥 전환·패킷당 문맥 전환, 위치 8곳 할당 수, 레인 대기·처리 P99·Max·깨어남/빈 깨어남/하나만 처리하고 잠듦 횟수·비율, 네트워크, 게이트웨이·월드 릴레이 수, 존 틱·밀림·단계 비율·이동 1건당 받은 사람 수)을 남기고 World·Zone은 10초 통계를 띄우지 않는다(같은 히스토그램을 비우며 읽는다).
  할당 계수기는 `perf.count_allocs`(1 기본, perf_ms 0이면 꺼짐) -- `Core::CountAlloc(EAllocSite)`(Core는 위치 이름만 알고 게임 개념을 모른다). 스레드별 값은 `Core::ProcessSampler`(`NtQuerySystemInformation`, 이름은 `SetThreadDescription` -- 붙이는 곳은 `Core::SetCurrentThreadName`(`Thread/ThreadName.h`) 하나, 스레드는 id + 생성 시각으로 짝짓는다 -- id 재사용).
  **계측이 결과를 바꾸지 않게**(12-07 리뷰): Core 계수기는 `Core::EnablePerfMetrics`가 레인·io 시작 전에 한 번에 켠다. 꺼져 있으면 모든 계수기가 relaxed 읽기 + 분기 하나(원자 더하기 없음, 레인은 시작 때 한 번 읽음). DB 실행 시간은 꺼져 있으면 시계를 읽지 않고 존 이동 수는 세지 않는다(남는 것은 지역 변수 더하기뿐, 문서 5절, 12-07 4차 리뷰 C1-07).
  켜면 여러 스레드가 더하는 계수기는 `Core::StripedCounters`(스레드마다 다른 칸, 끝난 스레드의 칸은 돌려받아 살아 있는 스레드끼리 겹치지 않음, 읽을 때 합침), 레인 계수기는 단일 작성자 store + 큐 잠금과 다른 캐시 라인. 줄은 `Core::PerfReporter`의 자기 스레드(`Perf`)가 남기고(계측 비용이 '기타'에 섞이지 않게)
  비율·초당 값 분모에 실제 경과 시간(두 프로세스 표본 시각 차이, 한 회차의 모든 줄이 같은 값)을 넘기며 회차마다 로그를 비운다(12-07 2차 리뷰).
  뜨자마자 **기준점 회차**를 한 번 돌고 줄은 버린다(기동 몫이 첫 줄에 섞이지 않게 -- 콜백은 기준점인지 모른 채 평소처럼 비우며 읽으면 된다). 회차 줄은 `Logger::Batch`로 모아 잠금 한 번에 **파일에만** 쓴다(줄마다 잠금 + 콘솔이면 같은 잠금을 쓰는 레인이 기다린다, 숫자는 문서 5절). 회차 안 예외는 그 회차 줄을 버리고 Error 한 줄 뒤 다음 회차(서버를 죽이지 않는다), 그 다음 회차는 기준점처럼 돌고 줄을 버린다(못 읽은 계수기가 두 회차 몫으로 섞이지 않게, 12-07 3차 리뷰). Stop 뒤 Start 다시 가능.
  스레드 이름은 (id, 생성 시각)마다 한 번 읽고, 생성 1초 뒤에도 없으면 빈 이름으로 확정한다. OS 표본 실패(스레드 목록 빔)를 낀 차이는 스레드 줄·문맥 전환을 비운다(평생 누적이 튀지 않게). 존 유닛 수는 `UnitContainer`가 편입·파괴 때 고친 값(전 유닛 순회 없음). Fanout 할당은 대상 목록·본문은 `FanoutTo`, 시야 통지의 격자 목록은 `ReceiversOf`가 센다(용량 0 = 빈 vector 는 할당이 아니라 세지 않는다, 4차 리뷰 C1-05). `Logger::Batch` 는 로그 파일이 없으면 모은 줄을 콘솔로 쓴다(C1-06). 존 LagMs는 틱 타이머의 원래 박자(`RepeatingTimer::DueAt`)부터, 건너뛴 박자는 TickBypass. 비용 숫자는 문서 5절(`MetricsTests` `DISABLED_CostBench`).
  봇 측정 모드 `--mode=gather|handoff|login`(기본 wander, 설명은 `Tools/StressBot/Program.cs` 맨 위), 지연 집계는 `Net/LatencyStats.cs`(고정 크기 히스토그램, P50·P99 오차 0.8% 이하), 받은 시각은 `InboundPacket.ReceivedAt`(수신 Task가 찍음).
  모으기는 `Scripts/perf.ps1 -Mode gather,handoff,login,idle,memory -Bots 50 -Duration 30` → `.perf/<시각>/<모드>/`(로컬 전용, `.gitignore`): 설정 사본에 `intervals.perf_ms` 를 덧붙여 서버를 새로 띄우고(같은 키는 뒤 줄이 이긴다) 끝나면 서버를 내린 뒤 프로세스 끝·포트 9000·9100·9200이 풀릴 때까지 기다린다. memory 는 봇이 살아 있을 때 잰 마지막 표본(resources.csv BotAlive).
  handoff 는 시한(`--handoff-every`) 안에 입장 통지가 없거나 다음 넘기가 먼저 오면 응답 없음으로 뺀다(`PendingLatency`). 응답은 표(들어갈 존 id)가 같고 보낸 뒤에 받은 것만 짝짓는다(12-07 4차 리뷰 C1-03).
  **측정 구간**(12-07 4차 리뷰 C1-02): 봇 `--duration`은 준비(전원 입장 + gather 모이는 원 도착·handoff 첫 목표 도착·wander `--home-zone` 그 존 입장 통지(도착 전에는 `--cross` 를 쓰지 않고 곧장 간다), login 은 계정 만들기, `Bot.IsReady`) 뒤의 측정 시간이다. 준비 끝 → `--warmup`초 → `[stress] measure-start <시각>` … `measure-end <시각>`(서버 로그와 같은 로컬 시각 형식, `Stats.MarkMeasureStart/End`), 지연 표본(chatMs·handoffMs·pickupMs·응답 없음)은 그 안에서만 센다. `--prepare-timeout`(60)초 안에 준비가 안 끝나면 측정 없이 실패.
  perf.ps1 은 그 구간 안의 [Perf] 회차(줄 시각 - PerfMs ≥ 시작, ≤ 끝)만 `perf.log`(전부는 `perf-all.log`), 자원 표본은 `From`·`To`가 구간 안인 것만(`resources.csv` InWindow) 요약에 쓰고 summary 에 구간 시작·끝·봇 종료 코드를 적는다. 한 모드가 실패해도(서버가 못 뜸·포트가 안 풀림) 그 모드 결과를 남기고 다음 모드를 돈다(실패한 모드가 있으면 종료 코드 1). 봇 로그인 측정의 `GameLink.WaitForPacketAsync` 는 걸기를 `Interlocked.Exchange`, 수신 루프가 어떻게 끝나든 깨운다.
- **성능 개선은 개선 전·후를 같은 조건으로 벤치마크해 기록한다**(2026-12-03 사용자 요청). 개선 전 커밋을 worktree로 빌드해 같은
  부하(봇 수·시간·설정)·같은 측정 시점으로 돌리고, 표에 조건(커밋, 봇 수, 시간, 측정 시점, 반복 횟수)을 같이 적는다. 다른 실행의 값은 섞지 않는다.
  부하 벤치는 `Tools/StressBot/bench.ps1`, 기록은 `Docs/`.
- 리뷰 기록(`.review/`, `code-review/`), `STATUS.md`, `review.md`는 로컬 전용이다.
- 이름 규칙: Core는 namespace `Core` 한 단이다(모듈은 폴더로만 나눈다, 2026-12-03). Common은 `Common`, 서버 실행 파일은
  전역 namespace. 한 단이라 뜻이 모호한 이름은 모듈을 붙인다(`PacketHeader`, `PacketBuffer`, `PacketDispatcher`, `LogEntry`, `LogProxy`).
  읽기/쓰기 잠금 래퍼는 `Core::RwLocked`(`Core/Src/Sync`, 옛 이름 Mutexed).
- 변수 이름은 범위를 접두사로 적는다(2026-12-03, mmo-server-lab과 같은 규칙): 멤버 `_camel`, static(클래스·파일·함수 안) `s_camel`,
  `thread_local` `t_camel`, 전역 `g_camel`(되도록 쓰지 않음), 지역·매개변수 camel, 상수 `kPascal`. `_` 다음은 항상 소문자
  (`_`+대문자와 `__`는 표준 예약). 데이터 구조체의 public 필드는 접두사 없이 camel.
  **C# 도 같다**(멤버 `_camel`, static `s_camel` -- MS 공식 관례와 같고, C++ 이 이것을 따랐다). 2026-12-13 클라이언트·StressBot·ClientTests·CodeGen(생성하는 C# 포함)의 옛 뒤 `camel_` 이름(선언 약 290개, 2,200곳)을 모두 `_camel`(static 은 `s_camel`)로 바꿨다.
- 숫자를 하나 올리고 내리는 함수는 `Increment…`·`Decrement…`(2026-12-16 사용자 결정, C#·C++ 같음, .NET `Interlocked.Increment`와 같은 단어, 줄임말 `Inc`·`Dec`는 쓰지 않는다). 값을 돌려주면 바뀐 뒤 값(`++x`처럼). `Count…`는 개수를 계산해 돌려주는 함수(`CountOf`)에만 쓴다. n을 더하는 지표 함수(`Core::CountAlloc`)는 그대로.
- 클래스 하나를 파일 여러 개로 나눌 때 이름(2026-12-16 사용자 결정): C# `partial`은 점 `클래스.역할.cs`(`WorldScreen.Npcs.cs`), C++ 은 이어 붙이기 `클래스역할.cpp`(`ZoneAoi.cpp`, `Zone.Aoi.cpp` 처럼 점을 쓰지 않는다). 줄 수만 맞추려고 아무 데나 자르지 않고 역할 단위로 나눈다.
- 의존 방향: Core는 바깥을 include하지 않고 게임 개념(서버 종류, 존, 플레이어)을 모른다. Common은 서버 둘 이상이
  함께 쓰는 계약(패킷, id, 콘텐츠 상한, 노드 번호 대역). 서버끼리는 include하지 않는다.
