# 부하 벤치 한 번. 서버(start-servers.ps1)를 새로 띄우고 봇을 돌린 뒤, 봇이 끝난 직후(같은 시점) 서버 자원을 재고 서버를 내린다.
# 결과는 -OutFile 에 JSON 한 줄로 붙인다. 개선 전·후 비교는 커밋마다 worktree 를 만들어 -Root 로 넘긴다
# (서버·봇·설정이 모두 그 커밋 것이 된다).
#
#   powershell -ExecutionPolicy Bypass -File Tools\StressBot\bench.ps1 -Label after -OutFile bench.jsonl
#
# 재는 것
#   봇      : 판정(통과/실패), STALL 보고 줄 수와 그 최대 공백(초), 받은 패킷 수, 처치 수
#   서버    : 프로세스별 CPU 시간(초), 최대·마지막 메모리(MB) -- 서버를 이 실행에서 새로 띄우므로 이 실행만의 값이다
#   송신 적체: World·Gateway 로그의 "송신 적체" 중 최대 PendingFrames(10초마다 찍힌 값 기준)
#
# 맵 재구성(b2470bc, 존 6개·한 변 400) 앞과 뒤 커밋의 값은 직접 비교하지 않는다: 몬스터 수·배치·존 크기·존 서버 묶음이 다르다.
# 그 뒤 기본 wander 는 몬스터 없는 마을(존 1) 에서 시작해 --cross 확률로 월드 아무 지점을 골라 다른 존으로 넘어간 봇만 사냥하므로(마을로 다시 갈 수도 있다) 처치 수가 시간에 따라 늘어난다. 사냥 부하는 -BotArgs '--home-zone=5','--cross=0'(학살 숲 안만).
#
# 처치 수는 두 가지다. kills 는 봇 실행 전체(준비·끝맺음 2초 포함) 누적이고, measureKills·measureSec 은 봇이 찍는
# "측정 구간 처치" 줄(8aa57bd 부터 찍는다, 그 앞 커밋 봇은 빈 값)이다. 8aa57bd 부터 wander --home-zone 은 전원이 그 존에 들어간 뒤부터
# --duration 을 재므로 같은 -Duration 이어도 그 앞 커밋 봇보다 걷는 시간만큼 오래 돈다. 그래서 8aa57bd 앞뒤를 --home-zone 으로 잴 때는
# kills·packetsIn·서버 CPU 시간을 그대로 견주지 않는다: 처치는 두 쪽 모두 measureKills 가 있을 때만 그 값으로 견주고,
# 실행 길이 차이는 botRunSec(봇 실행 전체)·prepareSec(준비)으로 본다.

[CmdletBinding()]
param(
    [string]$Root = (Split-Path (Split-Path $PSScriptRoot -Parent) -Parent),
    [int]$Bots = 500,
    [int]$Duration = 240,
    [string]$Label = 'run',
    # 봇에 더 넘길 인자(예: '--skills=basic'). 그 커밋의 봇이 모르는 인자는 봇이 무시한다.
    [string[]]$BotArgs = @(),
    [Parameter(Mandatory = $true)][string]$OutFile
)

$ErrorActionPreference = 'Stop'
# 산출물·데이터 위치는 커밋마다 다르다(폴더 정리 전 커밋은 bin\·Data\, 뒤는 .out\bin\·Shared\Data\). 개선 전 커밋 worktree 도 이 스크립트로 잰다.
$bin = Join-Path $Root '.out\bin\x64\Release'
if (-not (Test-Path $bin)) { $bin = Join-Path $Root 'bin\x64\Release' }
if (-not (Test-Path $bin)) { throw "빌드가 없다: $(Join-Path $Root '.out\bin\x64\Release') (옛 배치 $bin 도 없음). README '빌드'대로 Release 로 빌드한다." }
$dataDir = Join-Path $Root 'Shared\Data'
if (-not (Test-Path $dataDir)) { $dataDir = Join-Path $Root 'Data' }
$logDir = Join-Path $bin 'logs'
$serverNames = 'GatewayServer', 'WorldServer', 'ZoneServer'

# 시작 전 검사만 이름 기준이다: 포트를 모든 worktree 가 같이 쓰고 start-servers.ps1 도 이름으로 거절하므로, 다른 worktree 서버가
# 떠 있으면 이 -Root 서버가 뜨지 못하고 봇이 그 서버에 붙는다. 자원 수집·끄기는 이 -Root 실행 파일만 본다.
$allNames = @('BotServer') + $serverNames
$binFull = [IO.Path]::GetFullPath((Resolve-Path $bin).ProviderPath).TrimEnd('\') + '\'
function Test-InBin($process) {
    [bool]($process.Path -and [IO.Path]::GetFullPath($process.Path).StartsWith($binFull, [StringComparison]::OrdinalIgnoreCase))
}
function Format-ServerList($processes) {
    ($processes | ForEach-Object { "$($_.Name) pid $($_.Id) $(if ($_.Path) { $_.Path } else { '(경로를 못 읽음)' })" }) -join '; '
}

$running = @(Get-Process -Name $allNames -ErrorAction SilentlyContinue)
if ($running) {
    throw "서버가 이미 떠 있다($(Format-ServerList $running)). 벤치는 서버를 새로 띄워야 이 실행만의 값이 나온다(Scripts\stop-servers.ps1)."
}

# 로그는 이어 쓰므로 시작 위치를 기억해 두고 이번 실행 몫만 읽는다.
$logOffsets = @{}
foreach ($name in 'world_server.log', 'gateway_server.log') {
    $path = Join-Path $logDir $name
    $logOffsets[$name] = if (Test-Path $path) { (Get-Item $path).Length } else { 0 }
}

$botLog = Join-Path ([IO.Path]::GetTempPath()) ("bench-{0}-{1}.log" -f $Label, (Get-Date -Format 'HHmmss'))
$servers = @()
$botExitCode = $null
$failure = $null
# 서버를 띄운 뒤로는 어떤 오류·Ctrl+C 에도 finally 에서 이 -Root 서버를 내린다. 오류는 결과 줄(verdict fail, error)로 남긴 뒤 다시 던진다.
try {
    $global:LASTEXITCODE = 0
    & (Join-Path $Root 'Scripts\start-servers.ps1') | Out-Null
    if ($LASTEXITCODE) { throw "start-servers.ps1 실패(종료 코드 $LASTEXITCODE)" }
    Start-Sleep -Seconds 3

    # Windows PowerShell 5.1 은 'Stop' 아래에서 네이티브 프로그램의 stderr 한 줄을 종료 오류로 바꾼다(봇이 처리 안 된 예외로 죽으면
    # 스크립트가 여기서 멈췄다). 봇의 성패는 종료 코드와 로그로 본다.
    # 데이터 표도 그 커밋 것(-Root 의 Shared\Data). 봇은 지금 폴더부터 데이터 폴더를 찾으므로 넘기지 않으면 다른 커밋 표를 읽는다.
    $ErrorActionPreference = 'Continue'
    & dotnet run -c Release --project (Join-Path $Root 'Tools\StressBot') -- "--bots=$Bots" "--duration=$Duration" "--data=$dataDir" @BotArgs *> $botLog
    $botExitCode = $LASTEXITCODE
    $ErrorActionPreference = 'Stop'

    # 봇이 끝난 직후. 모든 실행이 같은 시점에 잰다.
    $servers = @(foreach ($process in Get-Process $serverNames -ErrorAction SilentlyContinue | Where-Object { Test-InBin $_ }) {
        [ordered]@{
            name   = $process.Name
            cpuSec = [math]::Round($process.CPU, 1)
            peakMB = [math]::Round($process.PeakWorkingSet64 / 1MB)
            endMB  = [math]::Round($process.WorkingSet64 / 1MB)
        }
    })
}
catch {
    $failure = $_
}
finally {
    $ErrorActionPreference = 'Stop'
    # 이 -Root 의 실행 파일만 내린다: 이름으로 내리면 다른 worktree 에서 띄운 서버까지 내린다. 받는 쪽부터(stop-servers.ps1 과 같은 순서).
    $stopped = foreach ($name in @('BotServer', 'GatewayServer', 'ZoneServer', 'WorldServer')) {
        Get-Process -Name $name -ErrorAction SilentlyContinue | Where-Object { Test-InBin $_ } |
            ForEach-Object { Stop-Process -Id $_.Id -Force -ErrorAction SilentlyContinue; $_ }
    }
    # 사이에 스스로 끝난 프로세스로 Stop-Process 가 실패해도 멈추지 않는다: 못 내린 것은 아래 남은 서버 경고가 알린다.
    # Stop-Process 는 끝나기를 기다리지 않는다. 바로 이어 도는 다음 실행이 끝나는 중인 프로세스를 시작 전 검사에서 보지 않게 기다린다.
    if ($stopped) { $stopped | Wait-Process -Timeout 15 -ErrorAction SilentlyContinue }
    $left = @(Get-Process -Name $allNames -ErrorAction SilentlyContinue)
    if ($left) {
        # 경로를 못 읽었거나(-Root 를 subst·junction 으로 넘김 등) 다른 경로의 서버다. 다음 실행은 시작 전 검사에서 멈춘다.
        Write-Warning "내리지 못한 서버가 남았다($(Format-ServerList $left)). 이 -Root($binFull) 실행 파일만 내린다."
    }
}

function Get-NewLogText([string]$name) {
    $path = Join-Path $logDir $name
    if (-not (Test-Path $path)) { return '' }
    $stream = [IO.File]::Open($path, 'Open', 'Read', 'ReadWrite')
    try {
        [void]$stream.Seek($logOffsets[$name], 'Begin')
        return (New-Object IO.StreamReader($stream, [Text.Encoding]::UTF8)).ReadToEnd()
    } finally { $stream.Dispose() }
}

function Get-MaxPending([string]$text) {
    $values = [regex]::Matches($text, '송신 적체 \. PendingFrames : (\d+)') | ForEach-Object { [int64]$_.Groups[1].Value }
    if ($values) { ($values | Measure-Object -Maximum).Maximum } else { 0 }
}

# 봇이 뜨기 전에 멈췄으면 로그가 없다. 빈 값으로 두고 결과 줄은 그대로 남긴다.
$bot = if (Test-Path $botLog) { [string](Get-Content $botLog -Encoding UTF8 -Raw) } else { '' }
$stallLines = [regex]::Matches($bot, 'STALL 봇 \d+개.*?최대 ([\d.]+)초')
$stallMax = if ($stallLines.Count) { ($stallLines | ForEach-Object { [double]$_.Groups[1].Value } | Measure-Object -Maximum).Maximum } else { 0 }
$final = [regex]::Match($bot, '\[stress\] 끝 .*')
$measure = [regex]::Match($bot, '\[stress\] 측정 구간 처치 (\d+)마리, ([\d.]+)초')
$prepare = [regex]::Match($bot, '\[stress\] 준비 끝 ([\d.]+)초')
$runSec = [regex]::Match($final.Value, '\[stress\] 끝 (\d+)초')

$result = [ordered]@{
    label             = $Label
    commit            = (& git -C $Root rev-parse --short HEAD)
    bots              = $Bots
    durationSec       = $Duration
    verdict           = if (-not $failure -and $botExitCode -eq 0 -and $bot -match '\[stress\] 통과') { 'pass' } else { 'fail' }
    error             = if ($failure) { [string]$failure } else { $null }
    botExitCode       = $botExitCode
    stallReports      = $stallLines.Count
    stallMaxSec       = $stallMax
    packetsIn         = [int64]([regex]::Match($final.Value, ' in=(\d+)').Groups[1].Value)
    kills             = [int64]([regex]::Match($final.Value, ' kills=(\d+)').Groups[1].Value)
    measureKills      = if ($measure.Success) { [int64]$measure.Groups[1].Value } else { $null }
    measureSec        = if ($measure.Success) { [double]$measure.Groups[2].Value } else { $null }
    prepareSec        = if ($prepare.Success) { [double]$prepare.Groups[1].Value } else { $null }
    botRunSec         = if ($runSec.Success) { [int64]$runSec.Groups[1].Value } else { $null }
    packetsOut        = [int64]("0" + [regex]::Match($final.Value, ' out=(\d+)').Groups[1].Value)
    bytesIn           = [int64]("0" + [regex]::Match($final.Value, ' bytesIn=(\d+)').Groups[1].Value)
    attacks           = [int64]("0" + [regex]::Match($final.Value, ' attacks=(\d+)').Groups[1].Value)
    attackNotifies    = [int64]("0" + [regex]::Match($final.Value, ' attackNotifies=(\d+)').Groups[1].Value)
    skillNotifies     = [int64]("0" + [regex]::Match($final.Value, ' skillNotifies=(\d+)').Groups[1].Value)
    castsCanceled     = [int64]("0" + [regex]::Match($final.Value, ' castsCanceled=(\d+)').Groups[1].Value)
    othersAttacks     = [int64]("0" + [regex]::Match($final.Value, ' othersAttacks=(\d+)').Groups[1].Value)
    warned            = [int64]("0" + [regex]::Match($final.Value, ' warned=(\d+)').Groups[1].Value)
    leadMs            = [int64]("0" + [regex]::Match($final.Value, ' leadMs=(\d+)').Groups[1].Value)
    worldMaxPending   = Get-MaxPending (Get-NewLogText 'world_server.log')
    gatewayMaxPending = Get-MaxPending (Get-NewLogText 'gateway_server.log')
    servers           = $servers
    botLog            = $botLog
}

($result | ConvertTo-Json -Compress -Depth 4) | Add-Content -Path $OutFile -Encoding UTF8
$result | ConvertTo-Json -Depth 4
if ($failure) { throw $failure }
