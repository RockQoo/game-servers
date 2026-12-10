# 부하 봇 한 번의 결과를 DB 에서 센다. 봇이 끝에 찍은 "봇이 받은 결과"(골드·아이템)와 "레벨"(레벨 합·경험치 합·레벨:명)과 같아야 한다.
#
# 사용법(PowerShell, 저장소 루트에서):
#   powershell -ExecutionPolicy Bypass -File Tools\StressBot\check-db.ps1 -Prefix sb1203193000_
#
# 접속 정보는 Src\Server\Sql\setup-db.ps1 이 만드는 로컬 개발용 기본값(game_db / 0000)이다.

[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$Prefix,
    [string]$Server = '127.0.0.1,1433'
)

$ErrorActionPreference = 'Stop'

# LIKE 의 _ 는 한 글자 와일드카드라 [_] 로 막는다.
$like = $Prefix.Replace('_', '[_]') + '%'
$query = @"
SET NOCOUNT ON;
SELECT COUNT(*) AS players FROM dbo.players WHERE player_name LIKE N'$like';
SELECT class_id, COUNT(*) AS players FROM dbo.players WHERE player_name LIKE N'$like' GROUP BY class_id ORDER BY class_id;
SELECT ISNULL(SUM(CAST(level AS INT)), 0) AS level_sum, ISNULL(SUM(CAST(exp AS BIGINT)), 0) AS exp_sum
  FROM dbo.players WHERE player_name LIKE N'$like';
SELECT level, COUNT(*) AS players FROM dbo.players WHERE player_name LIKE N'$like' GROUP BY level ORDER BY level;
SELECT ISNULL(SUM(c.amount), 0) AS gold_sum, COUNT(*) AS gold_rows
  FROM dbo.currencies c JOIN dbo.players p ON p.player_id = c.player_id
 WHERE p.player_name LIKE N'$like' AND c.currency_type = 1;
SELECT i.item_type, SUM(i.item_count) AS item_count, COUNT(*) AS stacks
  FROM dbo.items i JOIN dbo.players p ON p.player_id = i.player_id
 WHERE p.player_name LIKE N'$like' AND i.delete_ut = 0
 GROUP BY i.item_type ORDER BY i.item_type;
"@

& sqlcmd -S $Server -U game_db -P 0000 -d game_db -C -W -Q $query
