# 서버를 각자 콘솔 창으로 띄운다: World → Zone(zones.csv server 열마다 하나, 기본 1,2 / 3,6 / 4,5) → Gateway → BotServer.
# 어떤 존을 한 프로세스에 묶을지는 Shared/Data/zones.csv 의 server 열이 정한다(Scripts/zone-servers.ps1).
#
# 사용법(저장소 루트에서): powershell -ExecutionPolicy Bypass -File Scripts\start-servers.ps1
#   -Configuration Debug   Debug 빌드를 띄운다(기본 Release)
#   -Channels 2            존 프로세스를 채널마다 한 벌씩 띄운다(기본 1). 채널 2부터는 --channel=N 이 붙는다
#   -DevBots 10            개발 봇 수(bot.cfg dev_bots.count 대신, 기본 = 설정값). 봇은 BotServer 가 Gateway 로 붙인다
#
# 순서가 있는 이유: Zone과 Gateway가 기동할 때 World에 접속한다. 서버 간 링크는 기동 때 한 번만 잇고
# 다시 잇지 않으므로(README "알고 있는 한계"), World가 먼저 포트를 열어야 한다.

[CmdletBinding()]
param(
    [ValidateSet('Release', 'Debug')]
    [string]$Configuration = 'Release',

    [ValidateRange(1, 10)]
    [int]$Channels = 1,

    [ValidateRange(-1, 10000)]
    [int]$DevBots = -1
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'zone-servers.ps1')
$bin = Join-Path (Split-Path $PSScriptRoot -Parent) ".out\bin\x64\$Configuration"

foreach ($exe in @('WorldServer', 'ZoneServer', 'GatewayServer', 'BotServer')) {
    if (-not (Test-Path (Join-Path $bin "$exe.exe"))) {
        Write-Host "[start-servers] $bin\$exe.exe 가 없습니다. 먼저 빌드하세요(README '빌드')."
        exit 1
    }
}

if (Get-Process -Name WorldServer, ZoneServer, GatewayServer, BotServer -ErrorAction SilentlyContinue) {
    Write-Host '[start-servers] 이미 떠 있는 서버가 있습니다. Scripts\stop-servers.ps1 로 먼저 내리세요.'
    exit 1
}

function Start-Server([string]$Exe, [string[]]$Arguments = @()) {
    $process = if ($Arguments.Count -gt 0) {
        Start-Process -FilePath (Join-Path $bin "$Exe.exe") -ArgumentList $Arguments -WorkingDirectory $bin -PassThru
    }
    else {
        Start-Process -FilePath (Join-Path $bin "$Exe.exe") -WorkingDirectory $bin -PassThru
    }
    Write-Host "[start-servers] $Exe $($Arguments -join ' ') (pid $($process.Id))"
}

Start-Server 'WorldServer'
Start-Sleep -Seconds 2   # World가 DB 연결과 포트 열기를 마칠 시간
foreach ($channel in 1..$Channels) {
    # 1채널은 예전과 같은 인자(로그 이름·노드 번호도 그대로), 2채널부터 --channel 을 붙인다.
    $channelArg = if ($channel -gt 1) { @("--channel=$channel") } else { @() }
    foreach ($zones in Get-ZoneServerGroups) {
        Start-Server 'ZoneServer' (@($zones) + $channelArg)
    }
}
Start-Sleep -Seconds 1
Start-Server 'GatewayServer'
# 봇은 Gateway 로 들어오고 World 링크(9300)로 오프라인 시작을 받는다. 둘 다 늦게 떠도 다시 붙지만 로그가 깔끔하게 맨 끝에 띄운다.
Start-Sleep -Seconds 1
$botArgs = if ($DevBots -ge 0) { @("--dev-bots=$DevBots") } else { @() }
Start-Server 'BotServer' $botArgs
Write-Host '[start-servers] 클라이언트는 127.0.0.1:9000 으로 접속합니다. 끄려면 각 창에서 Ctrl+C.'
