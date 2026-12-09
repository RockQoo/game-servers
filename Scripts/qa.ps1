# 기본 QA: CodeGen 검사(자체 시험, 다시 만들어도 Gen 이 그대로인가, 커밋과 같은가) -> 서버 솔루션 빌드(경고 0) -> 잠금 패턴 검사 -> 테스트 실행 파일 13개 -> 클라이언트·부하 봇 빌드 -> 클라이언트 공용 코드 테스트(ClientTests).
# 하나라도 실패하면 종료 코드 1. 마지막 줄은 "QA: 테스트 실행 파일 N개, 통과 P, 실패 F, 경고 W".
# 서버가 떠 있으면 실행 파일을 덮어쓰지 못하므로 먼저 stop-servers.ps1 로 끈다.
param([string]$Configuration = 'Release')

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$msbuild = & $vswhere -latest -prerelease -requires Microsoft.Component.MSBuild -find 'MSBuild\**\Bin\MSBuild.exe' | Select-Object -First 1
if (-not $msbuild) { Write-Output 'QA: MSBuild 를 찾지 못했다'; exit 1 }

$failed = 0

# CodeGen: Shared/Schema/*.yml 에서 다시 만든 결과가 Gen 폴더와 바이트까지 같아야 한다(yml 만 고치고 안 돌렸거나 Gen 을 손으로 고치면 실패).
# 이어서 git 이 있고 Gen 이 이미 커밋돼 있으면 "다시 만든 Gen·Shared/Schema·Tools/CodeGen = 커밋"(git diff HEAD 0, 빠뜨린 새 파일 없음)까지 본다.
Write-Output '== CodeGen 검사'
# 생성기는 yml 오류를 stderr 로 찍는다. Stop 이면 PowerShell 5.1 이 그 줄을 예외로 바꿔 QA 가 집계 없이 멈추므로 이 절만 Continue.
$ErrorActionPreference = 'Continue'
foreach ($mode in @('--self-test', '--check')) {
    $out = & dotnet run --project 'Tools\CodeGen' -c $Configuration -v:q -- --root $root $mode 2>&1 | Out-String
    $code = $LASTEXITCODE
    Write-Output (($out.Trim() -split "`r?`n") | Select-Object -Last 3)
    if ($code -ne 0) { Write-Output $out.Trim(); Write-Output "CodeGen $mode : 실패"; $failed++ }
}
# 커밋 비교는 HEAD 기준(스테이지만 한 Gen 도 실패, 리뷰 C1-01). 검사 스크립트 자체 시험을 먼저 돌린다.
foreach ($script in @('check-gen-committed-test.ps1', 'check-gen-committed.ps1')) {
    $out = & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $root "Scripts\$script") 2>&1 | Out-String
    $code = $LASTEXITCODE
    Write-Output (($out.Trim() -split "`r?`n") | Select-Object -Last 1)
    if ($code -ne 0) { Write-Output $out.Trim(); Write-Output "CodeGen $script : 실패"; $failed++ }
}
$ErrorActionPreference = 'Stop'

Write-Output '== 서버 빌드'
$buildLog = & $msbuild 'Src\Server\Server.slnx' "-p:Configuration=$Configuration" '-p:Platform=x64' '-m' '-nologo' '-v:minimal' 2>&1 | Out-String
$buildOk = $LASTEXITCODE -eq 0
$warnings = ([regex]::Matches($buildLog, ': warning ')).Count
Write-Output $buildLog.Trim()
if (-not $buildOk) { Write-Output 'QA: 서버 빌드 실패'; exit 1 }
if ($warnings -gt 0) { Write-Output "서버 빌드 경고 $warnings 개"; $failed++ }

# 잠금 패턴: 한 식 안의 잠금 두 개(교착 패턴), 같은 칸 여러 번 잠금. 일부러 쓴 줄은 '// lock-ok: 이유'.
foreach ($mode in @('--self-test', '')) {
    $out = & node (Join-Path $root 'Scripts\check-locks.mjs') $mode 2>&1 | Out-String
    Write-Output $out.Trim()
    if ($LASTEXITCODE -ne 0) { $failed++ }
}

# 존 배치 생성기: 커밋된 spawns.csv·props.csv = 생성 결과, 정렬 구현과 무관, max_monsters 검사.
$out = & node --test (Join-Path $root 'Tools\ZoneLayout\build-layout-test.mjs') 2>&1 | Out-String
Write-Output (($out.Trim() -split "`r?`n") | Where-Object { $_ -match '^\S*\s*(pass|fail) ' })
if ($LASTEXITCODE -ne 0) { Write-Output $out.Trim(); Write-Output 'build-layout-test : 실패'; $failed++ }

$tests = @('BaseTests', 'SyncTests', 'MetricsTests', 'TaskTests', 'PacketTests', 'LogTests', 'TimerTests',
           'PipelineTests', 'NetworkTests', 'DbTests', 'GatewayTests', 'WorldTests', 'ZoneTests', 'BotServerTests')
$passedExe = 0
foreach ($name in $tests) {
    $exe = Join-Path $root ".out\bin\x64\$Configuration\$name.exe"
    if (-not (Test-Path $exe)) { Write-Output "$name : 실행 파일 없음"; $failed++; continue }
    $out = & $exe '--gtest_brief=1' 2>&1 | Out-String
    $summary = ($out -split "`n" | Where-Object { $_ -match '^\[  (PASSED|FAILED|SKIPPED) ' }) -join ' / '
    if ($LASTEXITCODE -eq 0) {
        $passedExe++
        Write-Output "$name : 통과 $summary"
    } else {
        $failed++
        Write-Output "$name : 실패 (종료 코드 $LASTEXITCODE)"
        Write-Output $out.Trim()
    }
}

foreach ($project in @('Src\Client\GameClient.csproj', 'Tools\StressBot\StressBot.csproj')) {
    Write-Output "== $project 빌드"
    $out = & dotnet build $project -c $Configuration -nologo -v:quiet 2>&1 | Out-String
    if ($LASTEXITCODE -ne 0) { Write-Output $out.Trim(); Write-Output "$project : 빌드 실패"; $failed++ }
    else { Write-Output "$project : 빌드 성공" }
}

# Src/Client/Scripts/Net 의 Godot 을 모르는 코드(예고 짝짓기·시전 잠금·패킷 읽기) 단위 테스트(MSTest).
Write-Output '== Tools\ClientTests 테스트'
$out = & dotnet test 'Tools\ClientTests' -c $Configuration -nologo -v:quiet 2>&1 | Out-String
$summary = ($out -split "`n" | Where-Object { $_ -match '(통과|실패|Passed|Failed)!' }) -join ' / '
if ($LASTEXITCODE -ne 0) { Write-Output $out.Trim(); Write-Output 'Tools\ClientTests : 실패'; $failed++ }
else { Write-Output "Tools\ClientTests : $($summary.Trim())" }

Write-Output "QA: 테스트 실행 파일 $($tests.Count)개, 통과 $passedExe, 실패 $failed, 경고 $warnings"
if ($failed -gt 0) { exit 1 }
exit 0
