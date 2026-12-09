# 데모 한 번에 띄우기: 서버 6개(start-servers.ps1) → 부하 봇(새 콘솔 창) → Godot 클라이언트 창.
#
# 사용법(저장소 루트에서): powershell -ExecutionPolicy Bypass -File Scripts\demo.ps1
#   -Bots 50               봇 수(기본 50). 봇은 초당 50명씩 붙고(봇 600명 실측 10초에 502명), 준비 시한은 봇 수에 맞춰 늘린다(2000명이면 40 + 60 = 100초)
#   -Minutes 15            봇이 도는 시간(분, 기본 15)
#   -Name rockqoo          클라이언트 로그인 이름(기본 rockqoo). 없는 이름이면 직업 선택 화면이 뜬다
#   -Configuration Debug   Debug 서버를 띄운다(기본 Release). 봇은 늘 Release 로 돈다
#   -HomeZone 5            봇이 돌 존(기본 5 = 학살 숲, 마을 바로 아래). 0 이 아니면 --cross=0 을 같이 넘겨 그 존 안만 돈다. 0 이면 들어온 존(몬스터 없는 마을) 안을 돈다
#
# 몬스터 수는 이 스크립트가 아니라 zone.cfg 의 spawn.scale(1~100, 마리 수 배수)로 바꾼다 -- 실행 파일 옆
# .out\bin\x64\<구성>\config\zone.cfg 를 고치고 띄운다(빌드하면 Src\Server\Config\zone.cfg 로 다시 덮인다).
# 서버는 끝나도 그대로 둔다. 끄려면 Scripts\stop-servers.ps1.

[CmdletBinding()]
param(
    [ValidateRange(1, 2000)]
    [int]$Bots = 50,

    [ValidateRange(1, 1440)]
    [int]$Minutes = 15,

    [ValidatePattern('^\S+$')]
    [string]$Name = 'rockqoo',

    [ValidateSet('Release', 'Debug')]
    [string]$Configuration = 'Release',

    # 봇이 돌 존. 입장 존(마을, 존 1)에는 몬스터가 없어서 0(지금 존)이면 --cross 확률로 월드 아무 지점을 골라 다른 존으로 넘어간 봇만 사냥한다.
    [ValidateRange(0, 1000)]
    [int]$HomeZone = 5
)

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent

# Godot: PATH 의 godot 이 있으면 그것, 없으면 winget 설치 폴더의 .NET 판(콘솔 판이 아닌 것).
function Find-Godot {
    $onPath = Get-Command godot -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($onPath) {
        return $onPath.Source
    }
    $pattern = Join-Path $env:LOCALAPPDATA 'Microsoft\WinGet\Packages\GodotEngine.GodotEngine.Mono_*\*\Godot_*_mono_win64.exe'
    $found = Get-ChildItem $pattern -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -notlike '*_console.exe' } |
        Sort-Object LastWriteTime -Descending |
        Select-Object -First 1
    if ($found) {
        return $found.FullName
    }
    return $null
}

$godot = Find-Godot
if (-not $godot) {
    Write-Host '[demo] Godot(.NET) 를 찾지 못했습니다. PATH 에 godot 을 두거나 winget 으로 GodotEngine.GodotEngine.Mono 를 설치하세요.'
    exit 1
}

# 1. 서버 6개. 이미 떠 있거나 빌드가 없으면 start-servers.ps1 이 알리고 끝낸다.
& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'start-servers.ps1') -Configuration $Configuration
if ($LASTEXITCODE -ne 0) {
    exit $LASTEXITCODE
}
Start-Sleep -Seconds 3   # Zone·Gateway 가 World 에 붙을 시간

# 2. 부하 봇(새 콘솔 창). 끝나도 창을 남겨 마지막 집계를 볼 수 있게 한다.
$seconds = $Minutes * 60
# --home-zone 만 주면 봇은 목표를 고를 때마다 --cross(기본 0.2) 확률로 월드 아무 지점으로 나간다.
$zoneArgs = if ($HomeZone -ne 0) { "--home-zone=$HomeZone --cross=0" } else { '--home-zone=0' }
# 준비(전원 접속·로그인, --home-zone 이면 그 존까지 걷기)가 --prepare-timeout 안에 안 끝나면 봇이 모두 멈춘다.
# 준비 시계는 접속 전에 시작하므로 시한 = 접속에 걸리는 시간(봇 수 / 접속 속도) + 로그인·걷기 여유 60초.
# 봇은 앞 봇 예정 시각 + 1/ramp 까지 기다리고 타이머 해상도만큼 늦은 것은 따라잡아 평균 접속 속도가 ramp 다(Tools/StressBot/RampSchedule.cs).
# 접속 루프가 멈추면 100ms(MaxLag) 몫만 따라잡고 그 넘는 시간만큼 접속이 늦게 끝나며(5초 멈춤이면 약 4.9초), 그 몫은 여유 60초에서 나간다.
$ramp = 50
$prepareTimeout = [math]::Ceiling($Bots / $ramp) + 60
$botCommand = "Set-Location '$root'; dotnet run -c Release --project Tools/StressBot -- --bots=$Bots --duration=$seconds --ramp=$ramp --prepare-timeout=$prepareTimeout $zoneArgs"
$bot = Start-Process -FilePath 'powershell' -ArgumentList @('-NoExit', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-Command', $botCommand) -WorkingDirectory $root -PassThru
Write-Host "[demo] StressBot 봇 $Bots 명, $Minutes 분, 존 $HomeZone (창 pid $($bot.Id))"

# 3. Godot 클라이언트 창.
$client = Start-Process -FilePath $godot -ArgumentList @('--path', (Join-Path $root 'Src\Client'), '--', "--name=$Name") -WorkingDirectory $root -PassThru
Write-Host "[demo] 클라이언트 --name=$Name (pid $($client.Id))"

Write-Host '[demo] 서버는 그대로 둡니다. 끄려면 Scripts\stop-servers.ps1 (몬스터 수는 config\zone.cfg 의 spawn.scale).'
