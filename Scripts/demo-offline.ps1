# 오프라인 모드 데모: 서버 6개(start-servers.ps1: World·Zone 3개·Gateway·BotServer) → Client1 창(보는 사람, 봇 패널 켬) → Client2 창(--offline-demo).
# Client2 가 마을(입장 존) 옆 사냥터 안 네 지점을 걸어가며 경로를 찍고 오프라인 모드를 시작한 뒤 로그인 화면으로 나간다. 그러면 BotServer 의 봇이
# 같은 캐릭터로 들어와 경로를 돌며 사냥한다. Client1 에는 그 캐릭터가 머리 위 "[오프라인] 사냥 중" 과 함께 보이고, 오른쪽 봇 패널에 지금 가지가 켜진다.
#
# 사용법(저장소 루트에서): powershell -ExecutionPolicy Bypass -File Scripts\demo-offline.ps1
#   -DevBots 4             개발 봇도 같이 띄운다(기본 0). 머리 위 "[봇] ..." 으로 구별된다
#   -Watcher watcher       Client1 로그인 이름(기본 watcher)
#   -Offliner offliner     Client2 로그인 이름(기본 offliner). Client2 를 다시 로그인하면 봇이 물러난다
#   -Headless              창 없이 돌리고 -Seconds 뒤 두 클라이언트의 요약 줄을 찍는다(자동 확인용)
#   -Seconds 60            -Headless 일 때 Client1 을 끝내는 시각(초)
#   -Configuration Debug   Debug 서버를 띄운다(기본 Release)
#
# 서버는 끝나도 그대로 둔다. 끄려면 Scripts\stop-servers.ps1.

[CmdletBinding()]
param(
    [ValidateRange(0, 1000)]
    [int]$DevBots = 0,

    [ValidatePattern('^\S+$')]
    [string]$Watcher = 'watcher',

    [ValidatePattern('^\S+$')]
    [string]$Offliner = 'offliner',

    [switch]$Headless,

    [ValidateRange(20, 3600)]
    [int]$Seconds = 60,

    [ValidateSet('Release', 'Debug')]
    [string]$Configuration = 'Release'
)

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent

# Godot: PATH 의 godot 이 있으면 그것, 없으면 winget 설치 폴더의 .NET 판(demo.ps1 과 같다). 헤드리스는 출력을 받으려고 콘솔 판을 쓴다.
function Find-Godot([bool]$Console) {
    $onPath = Get-Command godot -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($onPath) {
        return $onPath.Source
    }
    $pattern = Join-Path $env:LOCALAPPDATA 'Microsoft\WinGet\Packages\GodotEngine.GodotEngine.Mono_*\*\Godot_*_mono_win64*.exe'
    $found = Get-ChildItem $pattern -ErrorAction SilentlyContinue |
        Where-Object { ($_.Name -like '*_console.exe') -eq $Console } |
        Sort-Object LastWriteTime -Descending |
        Select-Object -First 1
    if ($found) {
        return $found.FullName
    }
    return $null
}

$godot = Find-Godot $Headless.IsPresent
if (-not $godot) {
    Write-Host '[demo-offline] Godot(.NET) 를 찾지 못했습니다. PATH 에 godot 을 두거나 winget 으로 GodotEngine.GodotEngine.Mono 를 설치하세요.'
    exit 1
}

# 1. 서버 6개. 이미 떠 있거나 빌드가 없으면 start-servers.ps1 이 알리고 끝낸다.
& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'start-servers.ps1') -Configuration $Configuration -DevBots $DevBots
if ($LASTEXITCODE -ne 0) {
    exit $LASTEXITCODE
}
Start-Sleep -Seconds 4   # Zone·Gateway·BotServer 가 World 에 붙을 시간

$clientPath = Join-Path $root 'Src\Client'
$outDir = Join-Path $root '.out\demo-offline'
New-Item -ItemType Directory -Force $outDir | Out-Null

function Start-Client([string]$Name, [string]$Class, [string[]]$Extra, [int]$QuitAfter) {
    $arguments = @('--path', $clientPath)
    if ($Headless) {
        $arguments = @('--headless') + $arguments
    }
    $arguments += @('--', "--name=$Name", '--auto', "--class=$Class") + $Extra
    if ($Headless) {
        $arguments += "--quit-after=$QuitAfter"
        return Start-Process -FilePath $godot -ArgumentList $arguments -WorkingDirectory $root -PassThru -NoNewWindow `
            -RedirectStandardOutput (Join-Path $outDir "$Name.log") -RedirectStandardError (Join-Path $outDir "$Name.err.log")
    }
    return Start-Process -FilePath $godot -ArgumentList $arguments -WorkingDirectory $root -PassThru
}

# 2. Client1(보는 사람): 입장 존(id 가 가장 작은 존)과 왼쪽(없으면 오른쪽) 존의 경계 가운데에 서 있는다.
#    Client2 의 데모 경로(WorldScreen.Bots.cs OfflineDemoRoute)가 그 경계에 걸쳐 있어 봇이 늘 보인다.
function Get-EntryBorderPoint {
    $path = Join-Path $root 'Shared\Data\zones.csv'
    $rows = [IO.File]::ReadAllLines($path, [Text.Encoding]::UTF8) | Where-Object { $_ -and -not $_.StartsWith('#') } | ConvertFrom-Csv
    $entry = $rows | Sort-Object { [int]$_.id } | Select-Object -First 1
    $size = [int]$entry.size
    $gridRows = ($rows | ForEach-Object { [int]$_.row } | Measure-Object -Maximum).Maximum + 1
    $west = $rows | Where-Object { [int]$_.column -eq [int]$entry.column - 1 -and $_.row -eq $entry.row }
    $x = [int]$entry.column * $size + $(if ($west) { 0 } else { $size })
    $y = ($gridRows - 1 - [int]$entry.row) * $size + $size / 2
    return "$x,$y"
}
$client1 = Start-Client $Watcher 'knight' @('--bot-panel', '--no-aoi', "--goto=$(Get-EntryBorderPoint)") $Seconds
Write-Host "[demo-offline] Client1 --name=$Watcher --bot-panel (pid $($client1.Id))"
Start-Sleep -Seconds 3

# 3. Client2(맡기는 사람): 경로를 찍고 오프라인을 시작하면 로그인 화면으로 나간다(헤드리스면 조금 뒤 끝난다).
$client2 = Start-Client $Offliner 'mage' @('--offline-demo', '--no-aoi') 25
Write-Host "[demo-offline] Client2 --name=$Offliner --offline-demo (pid $($client2.Id))"

if (-not $Headless) {
    Write-Host '[demo-offline] Client2 가 네 지점을 찍고 오프라인을 시작하면 Client1 에 봇이 보입니다. F7 봇 패널, 클릭으로 봇 고르기.'
    Write-Host '[demo-offline] 서버는 그대로 둡니다. 끄려면 Scripts\stop-servers.ps1.'
    exit 0
}

$client1.WaitForExit()
$client2.WaitForExit()
foreach ($name in @($Offliner, $Watcher)) {
    $log = Join-Path $outDir "$name.log"
    Get-Content $log -Encoding UTF8 | Select-String -Pattern '오프라인 시작|오프라인 봇 발견|개발 봇 발견|\[client\] 요약' | ForEach-Object { Write-Host "[$name] $($_.Line)" }
}
Write-Host "[demo-offline] 전체 출력: $outDir. 서버는 그대로 둡니다. 끄려면 Scripts\stop-servers.ps1."
