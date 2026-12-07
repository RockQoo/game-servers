# 부하 측정 한 번 = 결과 폴더 하나(.perf/<시각>/). 모드마다 서버 4개를 새로 띄워([Perf] 지표를 켠 설정 사본으로) 봇을 돌리고,
# 그 실행 몫의 서버 로그·[Perf] 줄·봇 출력·프로세스 자원(1초마다)을 모은 뒤 서버를 내린다. 숫자를 모으기만 하고 해석하지 않는다.
#
# 사용법(저장소 루트에서, 먼저 Release 빌드):
#   powershell -ExecutionPolicy Bypass -File Scripts\perf.ps1 -Mode gather
#   powershell -ExecutionPolicy Bypass -File Scripts\perf.ps1 -Mode wander,gather,handoff,login,idle,memory -Bots 50 -Duration 30
#
# 모드(-Mode, 여러 개면 차례로. 봇 쪽 설명은 Tools/StressBot/Program.cs 맨 위)
#   wander   기존 부하(돌아다니며 사냥·줍기)
#   gather   전원 한곳 + 1초마다 이동 + 2초마다 채팅 -- 봇이 받는 쪽 채팅 지연(chatMs P50/P99)을 찍는다
#   handoff  전원이 같은 때에 존 경계를 넘는다(-HandoffEvery 초마다) -- handoffMs
#   login    계정 -Bots 개를 만든 뒤 동시 -LoginConcurrency 개가 로그인을 되풀이 -- 초당 로그인 수, loginMs
#   idle     봇 0 -- 빈 서버(빈 Zone) CPU
#   memory   봇 수별(-MemoryBots, 기본 0,100,300) 서버 Private Bytes. 봇 수마다 서버를 새로 띄워 wander 로 -Duration 초 돌린다
#
# 결과(.perf/<시각>/<모드>/, memory 는 memory-<봇 수>/)
#   bot.log        봇 출력 전부(5초마다 집계 줄, 끝 요약)
#   logs/*.log     이번 실행 몫의 서버 로그(로그는 이어 쓰므로 시작 위치부터 잘라 온다)
#   perf.log       그중 [Perf] 줄만(프로세스·스레드 CPU, 문맥 전환, 할당, 레인, 네트워크, 월드·게이트웨이·존)
#   resources.csv  1초마다 서버 프로세스별 CPU%(코어 하나 = 100)·Private MB·스레드 수(PowerShell 이 밖에서 잰 값)
#   summary.txt    조건과 봇 끝 줄들
# memory 는 .perf/<시각>/memory.csv 에 봇 수·프로세스별 Private MB(봇이 살아 있을 때 잰 마지막 표본 -- resources.csv 의 BotAlive)를 모은다.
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
    $started += Start-Process (Join-Path $bin 'ZoneServer.exe') -ArgumentList '1,2', "`"$configDir\zone.cfg`"" -WorkingDirectory $bin -WindowStyle Minimized -PassThru
    $started += Start-Process (Join-Path $bin 'ZoneServer.exe') -ArgumentList '3,4', "`"$configDir\zone.cfg`"" -WorkingDirectory $bin -WindowStyle Minimized -PassThru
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

function Save-NewLogs([hashtable]$offsets, [string]$outDir) {
    $logsOut = Join-Path $outDir 'logs'
    New-Item -ItemType Directory -Force $logsOut | Out-Null
    $perfLines = New-Object System.Collections.Generic.List[string]
    foreach ($file in Get-ChildItem $logDir -Filter '*.log') {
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
            if ($line -match '\[Perf\]') { $perfLines.Add("$($file.BaseName) $line") }
        }
    }
    [IO.File]::WriteAllLines((Join-Path $outDir 'perf.log'), $perfLines, (New-Object Text.UTF8Encoding($false)))
    return $perfLines.Count
}

# 1초마다 서버 프로세스 자원을 잰다. $IsRunning 이 거짓이 되거나 $Seconds 가 지나면 끝난다. 표본 목록을 돌려준다.
# 표본마다 BotAlive(재기 직전 $IsRunning) -- 1초 자는 사이 봇이 끝날 수 있어 마지막 표본이 봇이 끊은 뒤일 수 있다(12-07 2차 리뷰 C1-08).
function Watch-Resources([scriptblock]$IsRunning, [double]$Seconds) {
    $samples = New-Object System.Collections.Generic.List[object]
    $previous = @{}
    $clock = [Diagnostics.Stopwatch]::StartNew()
    while (& $IsRunning) {
        if ($Seconds -gt 0 -and $clock.Elapsed.TotalSeconds -ge $Seconds) { break }
        Start-Sleep -Milliseconds 1000
        $botAlive = [bool](& $IsRunning)
        $now = $clock.Elapsed.TotalSeconds
        foreach ($process in Get-Process $serverNames -ErrorAction SilentlyContinue) {
            try {
                $process.Refresh()
                $cpu = $process.TotalProcessorTime.TotalSeconds
                $key = $process.Id
                $cpuPct = if ($previous.ContainsKey($key)) {
                    ($cpu - $previous[$key].Cpu) / ($now - $previous[$key].At) * 100
                } else { [double]::NaN }
                $previous[$key] = @{ Cpu = $cpu; At = $now }
                if (-not [double]::IsNaN($cpuPct)) {
                    $samples.Add([pscustomobject]@{
                        Second    = [math]::Round($now, 1)
                        Process   = "$($process.ProcessName)#$($process.Id)"
                        CpuPct    = [math]::Round($cpuPct, 1)
                        PrivateMB = [math]::Round($process.PrivateMemorySize64 / 1MB, 1)
                        Threads   = $process.Threads.Count
                        BotAlive  = $botAlive
                    })
                }
            }
            catch { }   # 재는 사이에 끝난 프로세스
        }
    }
    return $samples
}

function Invoke-Measure([string]$name, [string]$botMode, [int]$botCount, [string[]]$extraArgs) {
    $outDir = Join-Path $run $name
    New-Item -ItemType Directory -Force $outDir | Out-Null
    Write-Host "[perf] $name -- 봇 $botCount, $Duration 초, 지표 ${PerfMs}ms$(if ($NoAllocs) { ', 할당 계수기 끔' })"

    $offsets = Get-LogOffsets
    $botLog = Join-Path $outDir 'bot.log'
    try {
        Start-Servers   # 하나라도 뜨지 못하면 던진다 -- 아래 finally 가 떠 있는 것을 내린다
        if ($botCount -gt 0) {
            $arguments = @("--mode=$botMode", "--bots=$botCount", "--duration=$Duration", "--data=`"$dataDir`"") + $extraArgs + $BotArgs
            $bot = Start-Process $botExe -ArgumentList $arguments -WorkingDirectory $root -NoNewWindow -PassThru `
                -RedirectStandardOutput $botLog -RedirectStandardError (Join-Path $outDir 'bot.err.log')
            # login 은 준비 단계(계정 만들기)가 있어 -Duration 보다 길다. 봇이 끝날 때까지 잰다.
            $samples = Watch-Resources { -not $bot.HasExited } 0
            $bot.WaitForExit()
        }
        else {
            Set-Content -Path $botLog -Value '[perf] 봇 없음' -Encoding UTF8
            $samples = Watch-Resources { $true } $Duration
        }
    }
    finally {
        Stop-PerfServers
    }

    $samples | Export-Csv (Join-Path $outDir 'resources.csv') -NoTypeInformation -Encoding UTF8
    $perfCount = Save-NewLogs $offsets $outDir
    $botLines = if (Test-Path $botLog) { Get-Content $botLog -Encoding UTF8 | Where-Object { $_ -match '^\[stress\] (끝|login 끝|gather|handoff|끊김|실패|통과)' } } else { @() }
    $summary = @(
        "모드 $name (봇 모드 $botMode), 봇 $botCount, $Duration 초, intervals.perf_ms $PerfMs, perf.count_allocs $(if ($NoAllocs) { 0 } else { 1 })",
        "[Perf] 줄 $perfCount 개, 자원 표본 $($samples.Count) 개"
    ) + $botLines
    [IO.File]::WriteAllLines((Join-Path $outDir 'summary.txt'), [string[]]$summary, (New-Object Text.UTF8Encoding($false)))
    $summary | ForEach-Object { Write-Host "[perf]   $_" }
    return $samples
}

foreach ($item in $Mode) {
    switch ($item) {
        'wander' { [void](Invoke-Measure 'wander' 'wander' $Bots @()) }
        'gather' { [void](Invoke-Measure 'gather' 'gather' $Bots @()) }
        'handoff' { [void](Invoke-Measure 'handoff' 'handoff' $Bots @("--handoff-every=$HandoffEvery")) }
        'login' { [void](Invoke-Measure 'login' 'login' $Bots @("--login-concurrency=$LoginConcurrency")) }
        'idle' { [void](Invoke-Measure 'idle' 'wander' 0 @()) }
        'memory' {
            $rows = foreach ($count in $MemoryBots) {
                $samples = Invoke-Measure "memory-$count" 'wander' $count @()
                # 봇이 살아 있을 때 잰 마지막 표본(봇 0 이면 -Duration 끝). 봇이 끝난 뒤 잰 표본은 세션 정리 중 값이라 쓰지 않는다.
                $alive = @($samples | Where-Object { $_.BotAlive })
                $last = ($alive | Measure-Object Second -Maximum).Maximum
                foreach ($sample in $alive | Where-Object { $_.Second -eq $last }) {
                    [pscustomobject]@{ Bots = $count; Process = $sample.Process -replace '#\d+$', ''; PrivateMB = $sample.PrivateMB; Second = $sample.Second }
                }
            }
            $rows | Export-Csv (Join-Path $run 'memory.csv') -NoTypeInformation -Encoding UTF8
            $rows | Format-Table -AutoSize | Out-String | Write-Host
        }
    }
}

Write-Host "[perf] 결과: $run"
