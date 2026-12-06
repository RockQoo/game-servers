# CodeGen 생성 파일(Gen 폴더)이 커밋(HEAD)과 같은지 본다. QA 가 codegen --check(다시 만든 결과 = 지금 Gen) 다음에 부른다.
#   다르면(고쳤거나, 스테이지만 하고 커밋하지 않았거나, git 에 없는 새 파일) 종료 코드 1. 제출 zip 은 git archive HEAD 라
#   "작업 트리 = 인덱스"가 아니라 "작업 트리 = HEAD"를 봐야 한다(리뷰 C1-01, 시험 scripts/check-gen-committed-test.ps1).
#   git 저장소가 아니거나 Gen 이 아직 한 번도 커밋되지 않았으면 볼 것이 없어 0.
param([string]$Root = (Split-Path -Parent $PSScriptRoot))

$ErrorActionPreference = 'Continue'
Set-Location $Root
$genDirs = @('Server/Common/Gen', 'Client/Scripts/Net/Gen')
$null = & git rev-parse --is-inside-work-tree 2>$null
if ($LASTEXITCODE -ne 0 -or -not (& git ls-files -- $genDirs)) {
    Write-Output 'CodeGen : git 저장소가 아니거나 커밋된 Gen 이 없어 커밋 비교는 건너뛴다'
    exit 0
}

$diff = & git diff --name-only HEAD -- $genDirs
$untracked = & git ls-files --others --exclude-standard -- $genDirs
if ($diff -or $untracked) {
    Write-Output "CodeGen : 커밋과 다른 생성 파일 $(@($diff) + @($untracked) -join ', ') -- 다시 만든 Gen 을 커밋한다"
    exit 1
}

Write-Output 'CodeGen : 생성 파일이 커밋과 같다(git diff HEAD 0)'
exit 0
