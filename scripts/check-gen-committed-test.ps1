# check-gen-committed.ps1 자체 시험(리뷰 C1-01 재현). 임시 git 저장소에 Gen 을 커밋한 뒤 경우마다 결과 코드를 본다.
#   깨끗함 0 / 고치고 스테이지 안 함 1 / 고치고 스테이지만 함 1(커밋과 다르다) / git 에 없는 새 파일 1.
# 통과하면 종료 코드 0. QA 가 돌린다.
$ErrorActionPreference = 'Continue'
$check = Join-Path $PSScriptRoot 'check-gen-committed.ps1'
$repo = Join-Path ([System.IO.Path]::GetTempPath()) ("check-gen-committed-test-" + [guid]::NewGuid().ToString('N'))
$failed = 0

function Invoke-Check([string]$label, [int]$expected) {
    $out = & powershell -NoProfile -ExecutionPolicy Bypass -File $check -Root $repo 2>&1 | Out-String
    $code = $LASTEXITCODE
    if ($code -eq $expected) {
        Write-Output "check-gen-committed-test: 통과 $label (종료 코드 $code)"
    } else {
        Write-Output "check-gen-committed-test: 실패 $label -- 종료 코드 $expected 를 기대했는데 $code : $($out.Trim())"
        $script:failed++
    }
}

try {
    New-Item -ItemType Directory -Force (Join-Path $repo 'Server/Common/Gen') | Out-Null
    Set-Location $repo
    & git init -q
    & git config core.autocrlf false
    [System.IO.File]::WriteAllText((Join-Path $repo 'Server/Common/Gen/A.h'), "// v1`n")
    & git add -A
    & git -c user.name=test -c user.email=test@example.invalid commit -q -m init

    Invoke-Check '커밋 그대로' 0

    [System.IO.File]::WriteAllText((Join-Path $repo 'Server/Common/Gen/A.h'), "// v2`n")
    Invoke-Check '고치고 스테이지 안 함' 1

    & git add -A
    Invoke-Check '고치고 스테이지만 함(커밋 안 함)' 1

    & git -c user.name=test -c user.email=test@example.invalid commit -q -m v2
    Invoke-Check '커밋함' 0

    [System.IO.File]::WriteAllText((Join-Path $repo 'Server/Common/Gen/B.h'), "// new`n")
    Invoke-Check 'git 에 없는 새 파일' 1
} finally {
    Set-Location $PSScriptRoot
    Remove-Item -Recurse -Force $repo -ErrorAction SilentlyContinue
}

Write-Output "check-gen-committed-test: 실패 $failed"
if ($failed -gt 0) { exit 1 }
exit 0
