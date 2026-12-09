# 부하 측정 한 번 = 결과 폴더 하나(.perf/<시각>/). 모드마다 서버(World·Gateway·Zone 들, Zone 묶음은 zones.csv server 열)를 새로 띄워([Perf] 지표를 켠 설정 사본으로) 봇을 돌리고,
# 그 실행 몫의 서버 로그·[Perf] 줄·봇 출력·프로세스 자원(1초마다)을 모은 뒤 서버를 내린다. 숫자를 모으기만 하고 해석하지 않는다.
#
# 사용법(저장소 루트에서, 먼저 Release 빌드):
#   powershell -ExecutionPolicy Bypass -File Scripts\perf.ps1 -Mode gather
#   powershell -ExecutionPolicy Bypass -File Scripts\perf.ps1 -Mode wander,gather,handoff,login,idle,memory -Bots 50 -Duration 30
#
# 모드(-Mode, 여러 개면 차례로. 봇 쪽 설명은 Tools/StressBot/Program.cs 맨 위)
#   wander   기존 부하(돌아다니며 사냥·줍기). 맵 재구성(b2470bc) 뒤 입장 존(마을)에는 몬스터가 없어 --cross 확률로 월드 아무 지점을 골라 다른 존으로 넘어간 봇만 사냥한다(마을로 다시 갈 수도 있다). 사냥 부하는 -BotArgs '--home-zone=5','--cross=0'
#   gather   전원 한곳 + 1초마다 이동 + 2초마다 채팅 -- 봇이 받는 쪽 채팅 지연(chatMs P50/P99)을 찍는다
#   handoff  전원이 같은 때에 존 경계를 넘는다(-HandoffEvery 초마다) -- handoffMs. 경계는 첫 존(마을)의 오른쪽 변이라 맵 재구성 뒤에는
#            존 1(Zone 프로세스 1)과 존 3(Zone 프로세스 2) 사이, 곧 프로세스 사이 존 이동이다(전에는 같은 프로세스 안 존 1·2)
#   login    계정 -Bots 개를 만든 뒤 동시 -LoginConcurrency 개가 로그인을 되풀이 -- 초당 로그인 수, loginMs
#   idle     봇 0 -- 빈 서버(빈 Zone) CPU
#   memory   봇 수별(-MemoryBots, 기본 0,100,300) 서버 Private Bytes. 봇 수마다 서버를 새로 띄워 wander 로 -Duration 초 돌린다
#
# 결과(.perf/<시각>/<모드>/, memory 는 memory-<봇 수>/)
#   bot.log        봇 출력 전부(5초마다 집계 줄, 끝 요약)
#   logs/*.log     이번 실행 몫의 서버 로그(로그는 이어 쓰므로 시작 위치부터 잘라 온다)
#   perf.log       그중 측정 구간 안의 [Perf] 줄만(프로세스·스레드 CPU, 문맥 전환, 할당, 레인, 네트워크, 월드·게이트웨이·존)
#   perf-all.log   [Perf] 줄 전부(준비 단계 포함 -- 실패 원인을 볼 때)
#   resources.csv  1초마다 서버 프로세스별 CPU%(코어 하나 = 100)·Private MB·스레드 수(PowerShell 이 밖에서 잰 값), 재는 구간 From·To, InWindow
#   summary.txt    조건, 측정 구간 시작·끝, 봇 종료 코드, 구간 안 줄·표본 수와 프로세스별 자원, 실패, 봇 끝 줄들
# memory 는 .perf/<시각>/memory.csv 에 봇 수·프로세스별 Private MB(측정 구간 안에서 봇이 살아 있을 때 잰 마지막 표본 -- resources.csv 의 BotAlive)를 모은다.
#
# 측정 구간(12-07 4차 리뷰 C1-02): 봇은 준비(접속 램프·새 계정·모이는 곳까지 걷기, wander --home-zone=N 은 존 N 입장 통지까지 -- 그 전에는 --cross 를 쓰지 않는다,
# login 은 계정 만들기, 걷는 시간도 --prepare-timeout 60초 안)가 끝나면 "[stress] measure-start <시각>",
# -Duration 초 뒤 "[stress] measure-end <시각>"을 찍는다(-Duration 은 준비 뒤의 측정 시간, -Warmup 초는 준비 끝과 측정 시작 사이). 요약에는 그 구간
# 안의 [Perf] 회차(줄 시각 - PerfMs >= 시작, 줄 시각 <= 끝 -- 회차 전체가 구간 안)와 자원 표본(From >= 시작, To <= 끝)만 쓴다. idle 은 스크립트가
# 자원을 재기 시작한 때부터 -Duration 초. 봇이 표시를 남기지 않고 끝나면(준비 실패·빠른 실패) 구간 없음으로 적고, 한 모드가 실패해도 다음 모드를 돈다.
# 설정 사본은 .perf/<시각>/config/ (저장소 설정 + 뒤에 덧붙인 intervals.perf_ms·perf.count_allocs -- 같은 키는 뒤 줄이 이긴다).

[CmdletBinding()]
param(
    # 쉼표로 여러 개(-File 로 부르면 배열이 문자열 하나로 오므로 스크립트가 나눈다).
    [string[]]$Mode = @('gather'),
    [int]$Bots = 50,
    [int]$Duration = 30,
    [ValidateRange(100, 60000)]
    [int]$PerfMs = 1000,
    # 위치별 할당 계수기를 끈다(계수기 자체의 비용을 빼고 잴 때).
    [switch]$NoAllocs,
    [string[]]$MemoryBots = @('0', '100', '300'),
    [double]$HandoffEvery = 5,
    [int]$LoginConcurrency = 4,
    # 봇이 준비를 끝낸 뒤 측정 시작까지 더 기다리는 초(봇 --warmup).
    [double]$Warmup = 0,
    # 봇에 더 넘길 인자(예: '--skills=basic', '--gather=100,300').
    [string[]]$BotArgs = @()
)

$ErrorActionPreference = 'Stop'
$Mode = @($Mode | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
$known = 'wander', 'gather', 'handoff', 'login', 'idle', 'memory'
foreach ($item in $Mode) {
    if ($known -notcontains $item) { throw "-Mode $item 은 모른다($($known -join ', '))" }
}
$MemoryBots = @($MemoryBots | ForEach-Object { $_ -split ',' } | Where-Object { $_ } | ForEach-Object { [int]$_ })
$root = Split-Path $PSScriptRoot -Parent
. (Join-Path $PSScriptRoot 'zone-servers.ps1')
$bin = Join-Path $root '.out\bin\x64\Release'
$logDir = Join-Path $bin 'logs'
$serverNames = 'GatewayServer', 'WorldServer', 'ZoneServer'

foreach ($exe in 'WorldServer', 'ZoneServer', 'GatewayServer') {
    if (-not (Test-Path (Join-Path $bin "$exe.exe"))) { throw "$bin\$exe.exe 가 없다. 먼저 Release 빌드(README '빌드')." }
}
if (Get-Process $serverNames -ErrorAction SilentlyContinue) {
    throw '서버가 이미 떠 있다. 이 실행만의 값을 모으려면 서버를 새로 띄워야 한다(Scripts\stop-servers.ps1).'
}

# 봇은 한 번만 빌드하고 exe 를 바로 띄운다(dotnet run 이 실행마다 빌드를 확인하지 않게).
& dotnet build (Join-Path $root 'Tools\StressBot') -c Release -nologo -v q | Out-Null
if ($LASTEXITCODE -ne 0) { throw 'StressBot 빌드 실패' }
$botExe = Join-Path $root '.out\bin\StressBot\release\StressBot.exe'
$dataDir = Join-Path $root 'Shared\Data'

$run = Join-Path $root (".perf\" + (Get-Date -Format 'yyyyMMdd-HHmmss'))
$configDir = Join-Path $run 'config'
New-Item -ItemType Directory -Force $configDir | Out-Null

# 설정 사본: 저장소 설정 그대로 + 뒤에 지표 켜기. 실행 파일 옆 config/ 가 아니라 저장소 원본에서 복사한다(빌드가 복사한 것과 같다).
$tail = "`r`n# Scripts/perf.ps1 이 덧붙임`r`nintervals.perf_ms = $PerfMs`r`nperf.count_allocs = $(if ($NoAllocs) { 0 } else { 1 })`r`n"
foreach ($name in 'world.cfg', 'zone.cfg', 'gateway.cfg') {
    $text = [IO.File]::ReadAllText((Join-Path $root "Src\Server\Config\$name"), [Text.Encoding]::UTF8)
    [IO.File]::WriteAllText((Join-Path $configDir $name), $text + $tail, (New-Object Text.UTF8Encoding($false)))
}

function Start-Servers {
    $started = @()
    $started += Start-Process (Join-Path $bin 'WorldServer.exe') -ArgumentList "`"$configDir\world.cfg`"" -WorkingDirectory $bin -WindowStyle Minimized -PassThru
    Start-Sleep -Seconds 2   # World 가 DB 연결과 포트 열기를 마칠 시간(start-servers.ps1 과 같다)
    foreach ($zones in Get-ZoneServerGroups $root) {
        $started += Start-Process (Join-Path $bin 'ZoneServer.exe') -ArgumentList $zones, "`"$configDir\zone.cfg`"" -WorkingDirectory $bin -WindowStyle Minimized -PassThru
    }
    Start-Sleep -Seconds 1
    $started += Start-Process (Join-Path $bin 'GatewayServer.exe') -ArgumentList "`"$configDir\gateway.cfg`"" -WorkingDirectory $bin -WindowStyle Minimized -PassThru
    Start-Sleep -Seconds 3
    foreach ($process in $started) {
        if ($process.HasExited) { throw "$($process.ProcessName) 가 바로 끝났다(종료 코드 $($process.ExitCode)). 서버 로그를 보라: $logDir" }
    }
}

# 서버를 내리고 다 끝날 때까지 기다린다. 내리는 방식은 stop-servers.ps1 그대로(프로세스 강제 종료)이고, 서버는 [Perf] 회차마다 로그를
# 비우므로(Core::PerfReporter) 끝난 회차의 줄은 파일에 온전히 남는다. Stop-Process 는 끝나기를 기다리지 않으므로 프로세스가 사라지고
# 듣던 포트(클라이언트 9000, Gateway→World 9100, Zone→World 9200 -- README "실행")가 풀릴 때까지 기다린다 -- 안 그러면 다음 모드의
# 서버가 같은 포트를 열다 실패할 수 있다(12-07 리뷰 C1-08).
$serverPorts = 9000, 9100, 9200
function Stop-PerfServers {
    $running = @(Get-Process $serverNames -ErrorAction SilentlyContinue)
    & (Join-Path $root 'Scripts\stop-servers.ps1') | Out-Null
    foreach ($process in $running) {
        try { [void]$process.WaitForExit(15000) } catch { }
    }
    if (Get-Process $serverNames -ErrorAction SilentlyContinue) {
        throw '서버가 15초 안에 끝나지 않았다'
    }
    $deadline = (Get-Date).AddSeconds(30)
    while (Get-NetTCPConnection -State Listen -LocalPort $serverPorts -ErrorAction SilentlyContinue) {
        if ((Get-Date) -gt $deadline) { throw "포트($($serverPorts -join ', '))가 30초 안에 풀리지 않았다" }
        Start-Sleep -Milliseconds 200
    }
}

function Get-LogOffsets {
    $offsets = @{}
    if (Test-Path $logDir) {
        foreach ($file in Get-ChildItem $logDir -Filter '*.log') { $offsets[$file.Name] = $file.Length }
    }
    return $offsets
}

$timeFormat = 'yyyy-MM-dd HH:mm:ss.fff'   # 서버 로그 줄·봇 측정 표시와 같은 로컬 시각 형식

function ConvertFrom-LogTime([string]$text) {
    return [datetime]::ParseExact($text, $timeFormat, [Globalization.CultureInfo]::InvariantCulture)
}

# [Perf] 회차 줄이 측정 구간 안인가. 줄 시각은 그 회차를 닫은 때라 회차는 (줄 시각 - PerfMs, 줄 시각] 이다 -- 회차 전체가 구간 안일 때만 쓴다.
function Test-PerfLineInWindow([string]$line, $windowStart, $windowEnd) {
    if ($null -eq $windowStart -or $null -eq $windowEnd) { return $false }
    if ($line -notmatch '\[(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d{3})\]') { return $false }
    $at = ConvertFrom-LogTime $Matches[1]
    return ($at.AddMilliseconds(-$PerfMs) -ge $windowStart) -and ($at -le $windowEnd)
}

# 이번 실행 몫의 서버 로그를 잘라 오고 [Perf] 줄을 perf-all.log(전부)·perf.log(측정 구간 안)로 나눈다. 줄 수 두 개를 돌려준다.
function Save-NewLogs([hashtable]$offsets, [string]$outDir, $windowStart, $windowEnd) {
    $logsOut = Join-Path $outDir 'logs'
    New-Item -ItemType Directory -Force $logsOut | Out-Null
    $perfLines = New-Object System.Collections.Generic.List[string]
    $windowLines = New-Object System.Collections.Generic.List[string]
    $files = if (Test-Path $logDir) { @(Get-ChildItem $logDir -Filter '*.log') } else { @() }
    foreach ($file in $files) {
        $stream = [IO.File]::Open($file.FullName, 'Open', 'Read', 'ReadWrite')
        try {
            $start = if ($offsets.ContainsKey($file.Name) -and $offsets[$file.Name] -le $stream.Length) { $offsets[$file.Name] } else { 0 }
            [void]$stream.Seek($start, 'Begin')
            $text = (New-Object IO.StreamReader($stream, [Text.Encoding]::UTF8)).ReadToEnd()
        }
        finally { $stream.Dispose() }
        if ($text.Length -eq 0) { continue }
        [IO.File]::WriteAllText((Join-Path $logsOut $file.Name), $text, (New-Object Text.UTF8Encoding($false)))
        $lines = @($text -split "`r?`n")
        # 강제 종료로 마지막 줄이 줄바꿈 없이 잘렸으면(서버가 비우기 전 버퍼 몫) perf.log 에는 넣지 않는다. 끝난 회차의 줄은 서버가 비워 두었다.
        if (-not $text.EndsWith("`n")) { $lines = @($lines | Select-Object -SkipLast 1) }
        foreach ($line in $lines) {
            if ($line -notmatch '\[Perf\]') { continue }
            $perfLines.Add("$($file.BaseName) $line")
            if (Test-PerfLineInWindow $line $windowStart $windowEnd) { $windowLines.Add("$($file.BaseName) $line") }
        }
    }
    $utf8 = New-Object Text.UTF8Encoding($false)
    [IO.File]::WriteAllLines((Join-Path $outDir 'perf-all.log'), $perfLines, $utf8)
    [IO.File]::WriteAllLines((Join-Path $outDir 'perf.log'), $windowLines, $utf8)
    return @{ All = $perfLines.Count; InWindow = $windowLines.Count }
}

# 1초마다 서버 프로세스 자원을 잰다. $IsRunning 이 거짓이 되거나 $Seconds 가 지나면 끝난다. 표본 목록을 돌려준다.
# 표본마다 BotAlive(재기 직전 $IsRunning) -- 1초 자는 사이 봇이 끝날 수 있어 마지막 표본이 봇이 끊은 뒤일 수 있다(12-07 2차 리뷰 C1-08).
# From·To 는 그 CPU% 를 잰 벽시계 구간(앞 표본 ~ 이 표본) -- 측정 구간과 맞춰 자른다. InWindow 는 끝난 뒤 Set-ResourceWindow 가 채운다.
function Watch-Resources([scriptblock]$IsRunning, [double]$Seconds) {
    $samples = New-Object System.Collections.Generic.List[object]
    $previous = @{}
    $clock = [Diagnostics.Stopwatch]::StartNew()
    while (& $IsRunning) {
        if ($Seconds -gt 0 -and $clock.Elapsed.TotalSeconds -ge $Seconds) { break }
        Start-Sleep -Milliseconds 1000
        $botAlive = [bool](& $IsRunning)
        $now = $clock.Elapsed.TotalSeconds
        $wallNow = Get-Date
        foreach ($process in Get-Process $serverNames -ErrorAction SilentlyContinue) {
            try {
                $process.Refresh()
                $cpu = $process.TotalProcessorTime.TotalSeconds
                $key = $process.Id
                $before = if ($previous.ContainsKey($key)) { $previous[$key] } else { $null }
                $previous[$key] = @{ Cpu = $cpu; At = $now; Wall = $wallNow }
                if ($null -ne $before) {
                    $samples.Add([pscustomobject]@{
                        Second    = [math]::Round($now, 1)
                        Process   = "$($process.ProcessName)#$($process.Id)"
                        CpuPct    = [math]::Round(($cpu - $before.Cpu) / ($now - $before.At) * 100, 1)
                        PrivateMB = [math]::Round($process.PrivateMemorySize64 / 1MB, 1)
                        Threads   = $process.Threads.Count
                        BotAlive  = $botAlive
                        From      = $before.Wall
                        To        = $wallNow
                        InWindow  = $false
                    })
                }
            }
            catch { }   # 재는 사이에 끝난 프로세스
        }
    }
    return $samples
}

function Set-ResourceWindow([object[]]$samples, $windowStart, $windowEnd) {
    foreach ($sample in $samples) {
        $sample.InWindow = ($null -ne $windowStart) -and ($null -ne $windowEnd) -and ($sample.From -ge $windowStart) -and ($sample.To -le $windowEnd)
    }
}

function Save-Resources([object[]]$samples, [string]$path) {
    $columns = 'Second', 'Process', 'CpuPct', 'PrivateMB', 'Threads', 'BotAlive', 'From', 'To', 'InWindow'
    $rows = @($samples | ForEach-Object {
        $sample = $_
        [pscustomobject]@{
            Second = $sample.Second; Process = $sample.Process; CpuPct = $sample.CpuPct; PrivateMB = $sample.PrivateMB; Threads = $sample.Threads
            BotAlive = $sample.BotAlive; From = $sample.From.ToString($timeFormat); To = $sample.To.ToString($timeFormat); InWindow = $sample.InWindow
        }
    })
    if ($rows.Count -gt 0) {
        $rows | Select-Object $columns | Export-Csv $path -NoTypeInformation -Encoding UTF8
    }
    else {
        # 표본이 없으면(봇이 2초 안에 끝남 등) 머리줄만 -- 파일 모양이 모드마다 같게(12-07 4차 리뷰 C1-01).
        [IO.File]::WriteAllText($path, ('"' + ($columns -join '","') + '"' + "`r`n"), (New-Object Text.UTF8Encoding($true)))
    }
}

# 봇 출력의 측정 표시 줄(Tools/StressBot Stats.MarkMeasureStart/End).
function Get-BotWindow([string]$botLog) {
    $start = $null
    $end = $null
    if (Test-Path $botLog) {
        foreach ($line in [IO.File]::ReadAllLines($botLog, [Text.Encoding]::UTF8)) {
            if ($line -match '^\[stress\] measure-start (.+)$') { $start = ConvertFrom-LogTime $Matches[1].Trim() }
            elseif ($line -match '^\[stress\] measure-end (.+)$') { $end = ConvertFrom-LogTime $Matches[1].Trim() }
        }
    }
    return @{ Start = $start; End = $end }
}

function Invoke-Measure([string]$name, [string]$botMode, [int]$botCount, [string[]]$extraArgs) {
    $outDir = Join-Path $run $name
    New-Item -ItemType Directory -Force $outDir | Out-Null
    Write-Host "[perf] $name -- 봇 $botCount, 측정 $Duration 초, 지표 ${PerfMs}ms$(if ($NoAllocs) { ', 할당 계수기 끔' })"

    $offsets = Get-LogOffsets
    $botLog = Join-Path $outDir 'bot.log'
    $samples = @()
    $exitCode = $null
    $failure = $null
    $windowStart = $null
    $windowEnd = $null
    $windowNote = ''
    # 한 모드의 실패(서버가 못 뜸, 서버·포트가 안 풀림)가 결과 쓰기와 다음 모드를 막지 않게 여기서 잡는다(12-07 4차 리뷰 C1-01).
    try {
        try {
            Start-Servers   # 하나라도 뜨지 못하면 던진다 -- 아래 finally 가 떠 있는 것을 내린다
            if ($botCount -gt 0) {
                $arguments = @("--mode=$botMode", "--bots=$botCount", "--duration=$Duration", "--warmup=$Warmup", "--data=`"$dataDir`"") + $extraArgs + $BotArgs
                $bot = Start-Process $botExe -ArgumentList $arguments -WorkingDirectory $root -NoNewWindow -PassThru `
                    -RedirectStandardOutput $botLog -RedirectStandardError (Join-Path $outDir 'bot.err.log')
                $null = $bot.Handle   # 핸들을 잡아 두어야 끝난 뒤 ExitCode 를 읽을 수 있다(Start-Process -PassThru)
                # 준비 단계(계정 만들기·모이기)가 있어 -Duration 보다 길다. 봇이 끝날 때까지 잰다.
                $samples = @(Watch-Resources { -not $bot.HasExited } 0)
                $bot.WaitForExit()
                $exitCode = $bot.ExitCode
            }
            else {
                [IO.File]::WriteAllText($botLog, "[perf] 봇 없음`r`n", (New-Object Text.UTF8Encoding($false)))
                $windowStart = Get-Date
                $samples = @(Watch-Resources { $true } $Duration)
                $windowEnd = Get-Date
            }
        }
        finally {
            Stop-PerfServers
        }
    }
    catch {
        $failure = $_.Exception.Message
        Write-Warning "[perf] $name 실패: $failure"
    }

    if ($botCount -gt 0) {
        $window = Get-BotWindow $botLog
        $windowStart = $window.Start
        $windowEnd = $window.End
        if ($null -eq $windowStart) {
            $windowNote = '봇이 측정 시작 표시를 남기지 않았다(준비 실패·빠른 실패) -- 구간 안 값 없음, perf-all.log 를 보라'
        }
        elseif ($null -eq $windowEnd) {
            # 측정 중에 봇이 죽었다. 끝은 마지막 자원 표본까지로 둔다.
            $windowEnd = if ($samples.Count -gt 0) { ($samples | Sort-Object To | Select-Object -Last 1).To } else { $windowStart }
            $windowNote = '봇이 측정 끝 표시를 남기지 않았다 -- 끝은 마지막 자원 표본'
        }
    }
    elseif ($null -eq $windowStart -or $null -eq $windowEnd) {
        $windowNote = '자원을 재기 전에 실패했다(아래 실패)'
    }
    Set-ResourceWindow $samples $windowStart $windowEnd
    Save-Resources $samples (Join-Path $outDir 'resources.csv')
    $perfCount = Save-NewLogs $offsets $outDir $windowStart $windowEnd
    $inWindow = @($samples | Where-Object { $_.InWindow })

    $windowLine = if ($null -ne $windowStart -and $null -ne $windowEnd) {
        "측정 구간 $($windowStart.ToString($timeFormat)) ~ $($windowEnd.ToString($timeFormat)) ($([math]::Round(($windowEnd - $windowStart).TotalSeconds, 1)) 초)$(if ($windowNote) { " -- $windowNote" })"
    } else { "측정 구간 없음 -- $windowNote" }
    $resourceLines = @($inWindow | Group-Object { $_.Process } | Sort-Object Name | ForEach-Object {
        $cpu = $_.Group | Measure-Object CpuPct -Average -Maximum
        $memory = $_.Group | Measure-Object PrivateMB -Maximum
        "  $($_.Name): CpuPct 평균 $([math]::Round($cpu.Average, 1)) 최대 $($cpu.Maximum), PrivateMB 최대 $($memory.Maximum) (표본 $($_.Count))"
    })
    $botLines = if (Test-Path $botLog) {
        @([IO.File]::ReadAllLines($botLog, [Text.Encoding]::UTF8) | Where-Object { $_ -match '^\[stress\] (끝|login 끝|login 준비|준비|gather|handoff|끊김|실패|통과)' })
    } else { @() }
    $summary = @(
        "모드 $name (봇 모드 $botMode), 봇 $botCount, 측정 $Duration 초, 워밍업 $Warmup 초, intervals.perf_ms $PerfMs, perf.count_allocs $(if ($NoAllocs) { 0 } else { 1 })",
        $windowLine,
        "봇 종료 코드 $(if ($botCount -gt 0) { if ($null -ne $exitCode) { $exitCode } else { '-' } } else { '(봇 없음)' })",
        "[Perf] 줄 구간 안 $($perfCount.InWindow) 개 / 전체 $($perfCount.All) 개, 자원 표본 구간 안 $($inWindow.Count) 개 / 전체 $($samples.Count) 개",
        "자원(구간 안, 프로세스별):"
    ) + $resourceLines + @($(if ($failure) { "실패: $failure" })) + $botLines
    [IO.File]::WriteAllLines((Join-Path $outDir 'summary.txt'), [string[]]$summary, (New-Object Text.UTF8Encoding($false)))
    $summary | ForEach-Object { Write-Host "[perf]   $_" }
    return [pscustomobject]@{ Samples = $samples; Failure = $failure }
}

$failedModes = New-Object System.Collections.Generic.List[string]
foreach ($item in $Mode) {
    $result = $null
    try {
        switch ($item) {
            'wander' { $result = Invoke-Measure 'wander' 'wander' $Bots @() | Select-Object -Last 1 }
            'gather' { $result = Invoke-Measure 'gather' 'gather' $Bots @() | Select-Object -Last 1 }
            'handoff' { $result = Invoke-Measure 'handoff' 'handoff' $Bots @("--handoff-every=$HandoffEvery") | Select-Object -Last 1 }
            'login' { $result = Invoke-Measure 'login' 'login' $Bots @("--login-concurrency=$LoginConcurrency") | Select-Object -Last 1 }
            'idle' { $result = Invoke-Measure 'idle' 'wander' 0 @() | Select-Object -Last 1 }
            'memory' {
                $rows = @(foreach ($count in $MemoryBots) {
                    $result = Invoke-Measure "memory-$count" 'wander' $count @() | Select-Object -Last 1
                    if ($result.Failure) { $failedModes.Add("memory-$count") }
                    # 측정 구간 안에서 봇이 살아 있을 때 잰 마지막 표본(봇 0 이면 -Duration 끝). 봇이 끝난 뒤 잰 표본은 세션 정리 중 값이라 쓰지 않는다.
                    $alive = @($result.Samples | Where-Object { $_.BotAlive -and $_.InWindow })
                    if ($alive.Count -eq 0) { continue }
                    $last = ($alive | Measure-Object Second -Maximum).Maximum
                    foreach ($sample in $alive | Where-Object { $_.Second -eq $last }) {
                        [pscustomobject]@{ Bots = $count; Process = $sample.Process -replace '#\d+$', ''; PrivateMB = $sample.PrivateMB; Second = $sample.Second }
                    }
                })
                $memoryCsv = Join-Path $run 'memory.csv'
                if ($rows.Count -gt 0) {
                    $rows | Export-Csv $memoryCsv -NoTypeInformation -Encoding UTF8
                    $rows | Format-Table -AutoSize | Out-String | Write-Host
                }
                else {
                    [IO.File]::WriteAllText($memoryCsv, "`"Bots`",`"Process`",`"PrivateMB`",`"Second`"`r`n", (New-Object Text.UTF8Encoding($true)))
                    Write-Host '[perf]   memory: 구간 안 표본 없음'
                }
                $result = $null
            }
        }
        if ($null -ne $result -and $result.Failure) { $failedModes.Add($item) }
    }
    catch {
        # 결과 쓰기에서 난 오류도 다음 모드를 막지 않는다.
        $failedModes.Add($item)
        Write-Warning "[perf] $item 실패: $($_.Exception.Message)"
    }
}

Write-Host "[perf] 결과: $run"
if ($failedModes.Count -gt 0) {
    Write-Host "[perf] 실패한 모드: $($failedModes -join ', ')"
    exit 1
}
