# CodeGen: Shared/Schema/*.yml(서버·클라이언트가 같이 쓰는 enum·상수·패킷의 원본)에서 생성 코드를 다시 만든다.
#   출력: Src/Server/Common/Gen/*.h(C++), Src/Client/Scripts/Net/Gen/*.cs(C#, StressBot·ClientTests 도 링크),
#         패킷 바이트 테스트 Src/Server/ZoneServer/Tests/Gen/*BytesTest.cpp(ZoneTests)·Tools/ClientTests/Gen/*BytesTests.cs,
#         데이터 테이블 읽기(Shared/Schema/game-data.yml) Src/Server/ZoneServer/Src/Data/Gen/GameData.h·.cpp·Src/Client/Scripts/Net/Gen/GameData.cs. Gen 폴더는 생성기 것이라 손으로 고치지 않는다.
#   순서: yml 고치기 -> 이 스크립트 -> 그 다음 구현. yml 이 틀리면(이름·값 중복, 범위 초과, 예약값) 파일:줄을 찍고 아무것도 쓰지 않는다.
# 사용: Scripts\codegen.ps1            다시 만든다
#       Scripts\codegen.ps1 -Check     쓰지 않고 지금 Gen 이 원본과 같은지만 본다(QA)
#       Scripts\codegen.ps1 -SelfTest  검사기 자체 시험(Tools/CodeGen/SelfTest, QA)
param([switch]$Check, [switch]$SelfTest)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot

$codegenArgs = @()
if ($Check) { $codegenArgs += '--check' }
if ($SelfTest) { $codegenArgs += '--self-test' }

& dotnet run --project (Join-Path $root 'Tools\CodeGen') -c Release -v:q -- --root $root @codegenArgs
exit $LASTEXITCODE
