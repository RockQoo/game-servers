# 서버를 내린다. 정상 종료는 각 창에서 Ctrl+C 다(큐를 비우고 DB 쓰기를 마친 뒤 끝난다).
# 이 스크립트는 창이 많을 때 한 번에 내리는 용도이고, 프로세스를 바로 끝내므로 아직 DB에 쓰지 못한
# 변경은 남지 않는다.
#
# 사용법(저장소 루트에서): powershell -ExecutionPolicy Bypass -File Scripts\stop-servers.ps1

$processes = Get-Process -Name BotServer, GatewayServer, ZoneServer, WorldServer -ErrorAction SilentlyContinue
if (-not $processes) {
    Write-Host '[stop-servers] 떠 있는 서버가 없습니다.'
    exit 0
}

# 받는 쪽부터 내린다: BotServer(봇 접속) → Gateway(새 요청 차단) → Zone → World.
foreach ($name in @('BotServer', 'GatewayServer', 'ZoneServer', 'WorldServer')) {
    $processes | Where-Object Name -eq $name | ForEach-Object {
        Stop-Process -Id $_.Id -Force
        Write-Host "[stop-servers] $name (pid $($_.Id)) 종료"
    }
}
