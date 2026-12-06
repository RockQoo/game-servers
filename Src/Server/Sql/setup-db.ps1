# 게임 DB(game_db)를 준비한다: DB·로그인 만들기 → 스키마 적용 → (선택) 시드.
#
# 사용법(PowerShell, 저장소 루트에서):
#   powershell -ExecutionPolicy Bypass -File Src\Server\Sql\setup-db.ps1              # 스키마 + 시드
#   powershell -ExecutionPolicy Bypass -File Src\Server\Sql\setup-db.ps1 -SchemaOnly  # 시드 생략
#
# 관리자 접속은 기본이 Windows 인증(-E)이다. sa로 붙어야 하면 -SaPassword 를 준다.
# 서버 주소는 -Server(기본 127.0.0.1,1433)로 바꾼다. 로컬 설치든 포트를 연 컨테이너든 같다.
#
# 만드는 계정(game_db / 0000)은 **로컬 개발용 기본값**이다. WorldServer의 기본 연결 문자열이
# 이 값이고, 환경 변수 GAME_SERVERS_DB_CONN 이 있으면 서버는 그쪽을 쓴다.
# 다시 돌려도 된다: DB·로그인·사용자는 없을 때만 만들고, 스키마 파일은 CREATE OR ALTER 로 쓰여 있다.

[CmdletBinding()]
param(
    [string]$Server = '127.0.0.1,1433',
    [string]$SaPassword = '',
    [switch]$SchemaOnly
)

$ErrorActionPreference = 'Stop'

$dbName = 'game_db'
$dbUser = 'game_db'
$dbPassword = '0000'
$sqlDir = $PSScriptRoot

function Invoke-Sql([string[]]$Arguments) {
    & sqlcmd @Arguments
    if ($LASTEXITCODE -ne 0) {
        Write-Host '[setup-db] 실패했습니다. 위 오류 메시지를 확인하세요.'
        exit 1
    }
}

if (-not (Get-Command 'sqlcmd' -ErrorAction SilentlyContinue)) {
    Write-Host '[setup-db] sqlcmd 를 찾지 못했습니다. SQL Server 또는 SSMS 를 설치하면 같이 깔립니다.'
    exit 1
}

# -C: 자체 서명 인증서를 믿는다(개발용). -b: 오류를 종료 코드로 돌려준다. -f 65001: 파일을 UTF-8로 읽는다.
$admin = if ($SaPassword) { @('-S', $Server, '-U', 'sa', '-P', $SaPassword) } else { @('-S', $Server, '-E') }
$admin += @('-C', '-b', '-f', '65001')

& sqlcmd @admin -Q 'SELECT 1' | Out-Null
if ($LASTEXITCODE -ne 0) {
    Write-Host "[setup-db] $Server 에 관리자로 연결하지 못했습니다. 엔진이 떠 있는지, 인증 방식이 맞는지 확인하세요."
    exit 1
}

Write-Host "[setup-db] $dbName 데이터베이스와 로그인을 준비합니다."
Invoke-Sql ($admin + @('-Q', "IF DB_ID('$dbName') IS NULL CREATE DATABASE $dbName;"))
# CHECK_POLICY=OFF: 개발용 비밀번호가 Windows 암호 정책에 걸리지 않게 한다.
Invoke-Sql ($admin + @('-Q', "IF SUSER_ID('$dbUser') IS NULL CREATE LOGIN $dbUser WITH PASSWORD='$dbPassword', DEFAULT_DATABASE=$dbName, CHECK_POLICY=OFF;"))
Invoke-Sql ($admin + @('-d', $dbName, '-Q', "IF USER_ID('$dbUser') IS NULL CREATE USER $dbUser FOR LOGIN $dbUser; ALTER ROLE db_owner ADD MEMBER $dbUser;"))

# 스키마와 시드는 앱 계정으로 적용한다. 서버가 쓰는 권한만으로 충분한지가 여기서 드러난다.
$app = @('-S', $Server, '-U', $dbUser, '-P', $dbPassword, '-d', $dbName, '-C', '-b', '-f', '65001')

# 순서가 중요하다: mails·currencies·items 가 players.player_id 를 FK 로 참조한다.
# unique_keys 는 RUID 검증 도구(WorldServer.exe --idtest)용이라 게임 스키마는 아니지만 같이 깐다.
Write-Host '[setup-db] 스키마를 적용합니다.'
foreach ($file in @('players', 'mails', 'currencies', 'items', 'unique_keys')) {
    Write-Host "[setup-db]   $file.sql"
    Invoke-Sql ($app + @('-i', (Join-Path $sqlDir "$file.sql")))
}

if ($SchemaOnly) {
    Write-Host '[setup-db] 시드는 건너뜁니다(-SchemaOnly).'
}
else {
    Write-Host '[setup-db] 시드를 적용합니다. 계정 2만여 건이라 수십 초 걸릴 수 있습니다.'
    Invoke-Sql ($app + @('-i', (Join-Path $sqlDir 'seed.sql')))
}

Write-Host "[setup-db] 준비 완료: $Server / DB $dbName / 계정 $dbUser"
