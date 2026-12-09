# 기본 실행 배치: zones.csv 의 server 열이 같은 존끼리 한 ZoneServer 프로세스로 묶은 담당 목록("1,2")을 server 번호 순서로 돌려준다.
# start-servers.ps1·perf.ps1 이 점 소싱(. Scripts\zone-servers.ps1)으로 Get-ZoneServerGroups 를 부른다. 존 배치는 zones.csv 하나만 고치면 된다.
#
#   Get-ZoneServerGroups            -> @('1,2', '3,6', '4,5')
#   Get-ZoneServerGroups -Root <저장소 루트>

function Get-ZoneServerGroups([string]$Root = (Split-Path $PSScriptRoot -Parent)) {
    $path = Join-Path $Root 'Shared\Data\zones.csv'
    $lines = [IO.File]::ReadAllLines($path, [Text.Encoding]::UTF8) | Where-Object { $_ -and -not $_.StartsWith('#') }
    $rows = $lines | ConvertFrom-Csv
    # server 열이 없는 옛 표는 모두 1번(start-servers 가 프로세스 하나로 띄운다).
    $groups = $rows | Group-Object { if ($_.PSObject.Properties['server'] -and $_.server) { [int]$_.server } else { 1 } } |
        Sort-Object { [int]$_.Name }
    return @($groups | ForEach-Object { ($_.Group | ForEach-Object { [int]$_.id } | Sort-Object) -join ',' })
}
