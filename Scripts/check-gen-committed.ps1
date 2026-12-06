# CodeGen 생성 파일(Gen 폴더)과 그 원본(Shared/Schema)·생성기(Tools/CodeGen)가 커밋(HEAD)과 같은지 본다. QA 가 codegen --check(다시 만든 결과 = 지금 Gen) 다음에 부른다.
#   다르면(고쳤거나, 스테이지만 하고 커밋하지 않았거나, git 에 없는 새 파일) 종료 코드 1. 제출 zip 은 git archive HEAD 라
#   "작업 트리 = 인덱스"가 아니라 "작업 트리 = HEAD"를 봐야 한다(리뷰 C1-01, 시험 Scripts/check-gen-committed-test.ps1).
#   Gen 만 보면 yml(또는 생성기)을 고쳐 다시 만들고 Gen 만 커밋해도 통과해, zip 안 yml 로 codegen --check 가 실패한다(2차 리뷰 C1-03).
#   생성기 빌드 결과(bin·obj)는 .gitignore 라 --exclude-standard 로 빠진다.
#   git 저장소가 아니거나 Gen 이 아직 한 번도 커밋되지 않았으면 볼 것이 없어 0.
param([string]$Root = (Split-Path -Parent $PSScriptRoot))

$ErrorActionPreference = 'Continue'
Set-Location $Root
$genDirs = @('Src/Server/Common/Gen', 'Src/Client/Scripts/Net/Gen', 'Src/Server/ZoneServer/Tests/Gen', 'Tools/ClientTests/Gen', 'Src/Server/ZoneServer/Src/Data/Gen')
$paths = $genDirs + @('Shared/Schema', 'Tools/CodeGen')
$null = & git rev-parse --is-inside-work-tree 2>$null
if ($LASTEXITCODE -ne 0 -or -not (& git ls-files -- $genDirs)) {
    Write-Output 'CodeGen : git 저장소가 아니거나 커밋된 Gen 이 없어 커밋 비교는 건너뛴다'
    exit 0
}

$diff = & git diff --name-only HEAD -- $paths
$untracked = & git ls-files --others --exclude-standard -- $paths
if ($diff -or $untracked) {
    Write-Output "CodeGen : 커밋과 다른 생성·원본 파일 $(@($diff) + @($untracked) -join ', ') -- yml·생성기·다시 만든 Gen 을 같이 커밋한다"
    exit 1
}

Write-Output 'CodeGen : 생성 파일·Shared/Schema·Tools/CodeGen 이 커밋과 같다(git diff HEAD 0)'
exit 0
