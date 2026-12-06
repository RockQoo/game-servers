# check-gen-committed.ps1 자체 시험(리뷰 C1-01 재현). 임시 git 저장소에 Gen 을 커밋한 뒤 경우마다 결과 코드를 본다.
#   깨끗함 0 / 고치고 스테이지 안 함 1 / 고치고 스테이지만 함 1(커밋과 다르다) / git 에 없는 새 파일 1 /
#   새 파일 스테이지만 1 / Gen 파일 지움(커밋 안 함) 1 / yml·생성기만 고침(커밋 안 함) 1(리뷰 C1-03·C1-07).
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
    foreach ($dir in @('Src/Server/Common/Gen', 'Shared/Schema', 'Tools/CodeGen')) {
        New-Item -ItemType Directory -Force (Join-Path $repo $dir) | Out-Null
    }
    Set-Location $repo
    & git init -q
    & git config core.autocrlf false
    [System.IO.File]::WriteAllText((Join-Path $repo '.gitignore'), "bin/`nobj/`n")
    [System.IO.File]::WriteAllText((Join-Path $repo 'Shared/Schema/a.yml'), "# v1`n")
    [System.IO.File]::WriteAllText((Join-Path $repo 'Tools/CodeGen/Emitter.cs'), "// v1`n")
    [System.IO.File]::WriteAllText((Join-Path $repo 'Src/Server/Common/Gen/A.h'), "// v1`n")
    & git add -A
    & git -c user.name=test -c user.email=test@example.invalid commit -q -m init

    Invoke-Check '커밋 그대로' 0

    [System.IO.File]::WriteAllText((Join-Path $repo 'Src/Server/Common/Gen/A.h'), "// v2`n")
    Invoke-Check '고치고 스테이지 안 함' 1

    & git add -A
    Invoke-Check '고치고 스테이지만 함(커밋 안 함)' 1

    & git -c user.name=test -c user.email=test@example.invalid commit -q -m v2
    Invoke-Check '커밋함' 0

    [System.IO.File]::WriteAllText((Join-Path $repo 'Src/Server/Common/Gen/B.h'), "// new`n")
    Invoke-Check 'git 에 없는 새 파일' 1

    # 리뷰 C1-07: yml 을 지워 생성기가 Gen 파일을 지운 모양, 새 Gen 파일을 git add 만 한 모양.
    & git add -A
    Invoke-Check '새 파일을 스테이지만 함(커밋 안 함)' 1
    & git -c user.name=test -c user.email=test@example.invalid commit -q -m b
    Invoke-Check '새 파일 커밋함' 0

    Remove-Item (Join-Path $repo 'Src/Server/Common/Gen/B.h')
    Invoke-Check 'Gen 파일 지우고 커밋 안 함' 1
    & git add -A
    Invoke-Check 'Gen 파일 지우고 스테이지만 함' 1
    & git -c user.name=test -c user.email=test@example.invalid commit -q -m rm-b
    Invoke-Check 'Gen 파일 지우고 커밋함' 0

    # 리뷰 C1-03: 원본(Shared/Schema)·생성기(Tools/CodeGen)도 커밋과 같아야 한다. yml 만 고치고(커밋 안 함) Gen 은 그대로면 zip 의
    # yml 과 Gen 이 어긋난다. 생성기 빌드 결과(bin·obj)는 .gitignore 라 보지 않는다.
    [System.IO.File]::WriteAllText((Join-Path $repo 'Shared/Schema/a.yml'), "# v2`n")
    Invoke-Check 'yml 만 고치고 커밋 안 함' 1
    & git -c user.name=test -c user.email=test@example.invalid commit -q -am yml-v2
    Invoke-Check 'yml 커밋함' 0

    [System.IO.File]::WriteAllText((Join-Path $repo 'Shared/Schema/b.yml'), "# new`n")
    Invoke-Check 'git 에 없는 새 yml' 1
    Remove-Item (Join-Path $repo 'Shared/Schema/b.yml')

    [System.IO.File]::WriteAllText((Join-Path $repo 'Tools/CodeGen/Emitter.cs'), "// v2`n")
    Invoke-Check '생성기만 고치고 커밋 안 함' 1
    & git -c user.name=test -c user.email=test@example.invalid commit -q -am codegen-v2
    Invoke-Check '생성기 커밋함' 0

    New-Item -ItemType Directory -Force (Join-Path $repo 'Tools/CodeGen/bin') | Out-Null
    [System.IO.File]::WriteAllText((Join-Path $repo 'Tools/CodeGen/bin/CodeGen.dll'), "x")
    Invoke-Check '생성기 빌드 결과(무시 대상)만 생김' 0
} finally {
    Set-Location $PSScriptRoot
    Remove-Item -Recurse -Force $repo -ErrorAction SilentlyContinue
}

Write-Output "check-gen-committed-test: 실패 $failed"
if ($failed -gt 0) { exit 1 }
exit 0
