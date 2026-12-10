# 문법 검사(CLAUDE.md "문법은 최대한 타이트하게"): C++ 은 VS 에 들어 있는 clang-tidy(.clang-tidy), C# 은 dotnet format style(.editorconfig).
# 평소 빌드에는 붙지 않는다. 규칙별 위반 개수와 파일 목록을 .style/ 에 남긴다(로컬 전용).
# 기본은 보고만 하고 종료 코드 0. -Strict 면 위반이 하나라도 있으면 1. 도구가 못 돌면(clang-tidy 없음, 파싱 오류, dotnet format 실패) 언제나 2.
# C++ 은 MSBuild 로 각 vcxproj 의 컴파일 설정을 평가만 해서(-getItem:ClCompile) .style/cpp/compile_commands.json 을 만들고
# clang-tidy 를 파일 묶음마다 병렬로 돌린다. 테스트 프로젝트의 gtest 헤더(.out/vcpkg_installed)가 있어야 하므로 서버 빌드를 한 번 한 뒤 돌린다.
param(
    [switch]$Strict,
    [switch]$SkipCpp,
    [switch]$SkipCs,
    [int]$Jobs = [Environment]::ProcessorCount,
    [string]$Configuration = 'Release'
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root
$outDir = Join-Path $root '.style'
New-Item -ItemType Directory -Force $outDir | Out-Null
$utf8 = New-Object System.Text.UTF8Encoding $false
$started = Get-Date

$toolFailed = $false
# 위반 하나 = @{ Lang; Rule; File(저장소 기준 상대 경로); Line; Col; Message }
$violations = New-Object System.Collections.Generic.List[object]

function Get-RelativePath([string]$path) {
    $full = [System.IO.Path]::GetFullPath($path)
    if ($full.StartsWith($root, [StringComparison]::OrdinalIgnoreCase)) {
        return $full.Substring($root.Length).TrimStart('\', '/').Replace('\', '/')
    }
    return $full.Replace('\', '/')
}

function Test-GeneratedPath([string]$path) {
    return $path -match '[\\/]Gen[\\/]'
}

# ---------------------------------------------------------------- C++
if (-not $SkipCpp) {
    Write-Output '== C++ (clang-tidy)'
    $cppStarted = Get-Date
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    $vsPath = & $vswhere -latest -prerelease -requires Microsoft.Component.MSBuild -property installationPath | Select-Object -First 1
    $msbuild = & $vswhere -latest -prerelease -requires Microsoft.Component.MSBuild -find 'MSBuild\**\Bin\MSBuild.exe' | Select-Object -First 1
    $clangTidy = Join-Path $vsPath 'VC\Tools\Llvm\x64\bin\clang-tidy.exe'
    if (-not $msbuild -or -not (Test-Path $clangTidy)) {
        Write-Output "check-style: MSBuild 또는 clang-tidy 를 찾지 못했다($clangTidy). VS 설치 관리자에서 'C++ Clang tools for Windows' 를 넣는다."
        exit 2
    }
    $cppDir = Join-Path $outDir 'cpp'
    if (Test-Path $cppDir) { Remove-Item -Recurse -Force $cppDir }
    New-Item -ItemType Directory -Force $cppDir | Out-Null

    # 같은 소스를 서버와 그 서버 테스트가 같이 컴파일한다. 서버 프로젝트를 먼저 보고 파일마다 처음 만난 설정 하나만 쓴다.
    $projects = Get-ChildItem (Join-Path $root 'Src\Server') -Recurse -Filter '*.vcxproj' |
        Sort-Object @{ Expression = { $_.FullName -match '\\Tests\\' } }, FullName
    $entries = New-Object System.Collections.Generic.List[object]
    $seen = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::OrdinalIgnoreCase)
    foreach ($project in $projects) {
        $json = & $msbuild $project.FullName -nologo "-p:Configuration=$Configuration" '-p:Platform=x64' '-getItem:ClCompile' '-getProperty:IncludePath' 2>&1 | Out-String
        if ($LASTEXITCODE -ne 0) { Write-Output $json.Trim(); Write-Output "check-style: $($project.Name) 평가 실패"; exit 2 }
        $evaluated = $json | ConvertFrom-Json
        $systemIncludes = @($evaluated.Properties.IncludePath -split ';' | Where-Object { $_ })
        foreach ($item in @($evaluated.Items.ClCompile)) {
            $file = $item.FullPath
            if (Test-GeneratedPath $file) { continue }
            if (-not $seen.Add($file)) { continue }
            # clang-cl 모양 명령. 경고는 /w 로 끈다(컴파일 경고는 MSVC /W4 빌드가 본다). pch 는 cpp 맨 위 #include "pch.h" 를 그대로 읽는다.
            $arguments = New-Object System.Collections.Generic.List[string]
            # _USE_STD_VECTOR_ALGORITHMS=0: MSVC STL 의 벡터화 find 가 clang 에서 16바이트 타입(ClientRoute)에 static_assert 로 멈춘다(STL 쪽 문제, 검사 결과와 무관).
            $arguments.AddRange([string[]]@('clang-cl.exe', '/c', '/EHsc', '/w', '/utf-8', '/D_USE_STD_VECTOR_ALGORITHMS=0'))
            switch ($item.LanguageStandard) {
                'stdcpp20' { $arguments.Add('/std:c++20') }
                'stdcpplatest' { $arguments.Add('/std:c++latest') }
                default { $arguments.Add('/clang:-std=c++23') }
            }
            foreach ($define in @($item.PreprocessorDefinitions -split ';' | Where-Object { $_ })) { $arguments.Add("/D$define") }
            foreach ($dir in @($item.AdditionalIncludeDirectories -split ';' | Where-Object { $_ })) {
                # vcpkg(gtest) 헤더는 시스템 헤더로 둔다: 그 안의 진단은 검사 대상이 아니다.
                if ($dir -match 'vcpkg_installed') { $arguments.Add("/imsvc$dir") } else { $arguments.Add("/I$dir") }
            }
            foreach ($dir in $systemIncludes) { $arguments.Add("/imsvc$dir") }
            foreach ($forced in @($item.ForcedIncludeFiles -split ';' | Where-Object { $_ })) { $arguments.Add("/FI$forced") }
            $arguments.Add($file)
            $entries.Add([ordered]@{ directory = $project.DirectoryName; file = $file; arguments = $arguments.ToArray() })
        }
    }
    $missingGtest = -not (Test-Path (Join-Path $root '.out\vcpkg_installed\x64-windows\include\gtest'))
    if ($missingGtest) { Write-Output 'check-style: .out\vcpkg_installed 에 gtest 가 없다. 서버 솔루션을 한 번 빌드한 뒤 다시 돌린다.'; exit 2 }
    [System.IO.File]::WriteAllText((Join-Path $cppDir 'compile_commands.json'), (ConvertTo-Json -InputObject $entries.ToArray() -Depth 4), $utf8)
    Write-Output "파일 $($entries.Count)개, 병렬 $Jobs"

    # 파일을 번갈아 나눠 clang-tidy 프로세스 $Jobs 개에 준다(설정은 저장소 루트 .clang-tidy 를 clang-tidy 가 찾는다).
    $chunks = @{}
    for ($i = 0; $i -lt $entries.Count; $i++) {
        $slot = $i % $Jobs
        if (-not $chunks.ContainsKey($slot)) { $chunks[$slot] = New-Object System.Collections.Generic.List[string] }
        $chunks[$slot].Add($entries[$i].file)
    }
    $processes = @()
    foreach ($slot in $chunks.Keys) {
        $argLine = "-p `"$cppDir`" --quiet " + (($chunks[$slot] | ForEach-Object { "`"$_`"" }) -join ' ')
        $processes += Start-Process -FilePath $clangTidy -ArgumentList $argLine -NoNewWindow -PassThru `
            -RedirectStandardOutput (Join-Path $cppDir "out-$slot.txt") -RedirectStandardError (Join-Path $cppDir "err-$slot.txt")
    }
    $processes | Wait-Process

    $pattern = '^(?<file>[A-Za-z]:[^:]+):(?<line>\d+):(?<col>\d+): (?<sev>warning|error): (?<msg>.*?) \[(?<rule>[^\]]+)\]\s*$'
    $parseErrors = New-Object System.Collections.Generic.List[string]
    $keys = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::OrdinalIgnoreCase)
    foreach ($slot in $chunks.Keys) {
        foreach ($line in [System.IO.File]::ReadAllLines((Join-Path $cppDir "out-$slot.txt"))) {
            $m = [regex]::Match($line, $pattern)
            if (-not $m.Success) { continue }
            $rel = Get-RelativePath $m.Groups['file'].Value
            if ($m.Groups['sev'].Value -eq 'error' -or $m.Groups['rule'].Value -like 'clang-diagnostic-*') {
                # MSVC 만 받는 모양(예: 중첩 struct 를 기본 인자 {} 로, CWG 1397)도 여기서 실패로 센다.
                $parseErrors.Add("${rel}:$($m.Groups['line'].Value): $($m.Groups['msg'].Value)")
                continue
            }
            if (Test-GeneratedPath $rel) { continue }
            # 헤더 진단은 그 헤더를 include 한 파일마다 다시 나온다.
            if (-not $keys.Add("$rel|$($m.Groups['line'].Value)|$($m.Groups['col'].Value)|$($m.Groups['rule'].Value)")) { continue }
            $violations.Add([pscustomobject]@{ Lang = 'C++'; Rule = $m.Groups['rule'].Value; File = $rel
                Line = [int]$m.Groups['line'].Value; Col = [int]$m.Groups['col'].Value; Message = $m.Groups['msg'].Value })
        }
        # stderr 의 "Error while processing <파일>" 은 위 오류가 난 파일마다 나오므로 보지 않는다. 그 밖의 도구 오류만 센다.
        $err = [System.IO.File]::ReadAllText((Join-Path $cppDir "err-$slot.txt"))
        foreach ($line in ($err -split "`r?`n" | Where-Object { $_ -match 'error' -and $_ -notmatch 'Error while processing' })) { $parseErrors.Add($line.Trim()) }
    }
    $parseErrors = @($parseErrors | Sort-Object -Unique)
    [System.IO.File]::WriteAllLines((Join-Path $outDir 'cpp-parse-errors.txt'), [string[]]$parseErrors, $utf8)
    if ($parseErrors.Count -gt 0) {
        $toolFailed = $true
        Write-Output "check-style: clang-tidy 파싱 오류 $($parseErrors.Count)줄(.style/cpp-parse-errors.txt). 위반 개수를 믿을 수 없다."
        $parseErrors | Select-Object -First 10 | ForEach-Object { Write-Output "  $_" }
    }

    # 스마트 포인터 별칭(CLAUDE.md "규칙"): clang-tidy 에 없는 규칙이라 줄 단위 grep 으로 본다.
    # 오탐을 막으려고 좁게 잡는다: 우리 타입 = Src/Server 에서 class/struct 로 정의한 이름(Gen 제외)이고, std::shared_ptr<[Ns::]이름> 처럼
    # 인자가 그 이름 하나일 때만 센다. const 대상·커스텀 deleter·표준 타입·템플릿 인자는 별칭으로 쓸 수 없어 세지 않는다.
    # 별칭 정의 줄(using SPtr/WPtr/UPtr = ...)과 주석은 보지 않는다. 일부러 쓴 줄은 끝에 "// alias-ok: 이유".
    $aliasFiles = @(Get-ChildItem (Join-Path $root 'Src\Server') -Recurse -Include '*.h', '*.cpp' |
        Where-Object { -not (Test-GeneratedPath $_.FullName) -and $_.FullName -notmatch '\\\.vs\\' })
    $ourTypes = New-Object 'System.Collections.Generic.HashSet[string]'
    $typeDef = [regex]'^\s*(?:class|struct)\s+(?:\[\[[^\]]*\]\]\s*)?(?:alignas\([^)]*\)\s*)?(?<name>[A-Za-z_]\w*)\b[^;]*$'
    $fileLines = @{}
    foreach ($file in $aliasFiles) {
        $lines = [System.IO.File]::ReadAllLines($file.FullName)
        $fileLines[$file.FullName] = $lines
        foreach ($line in $lines) {
            $m = $typeDef.Match($line)
            if ($m.Success) { [void]$ourTypes.Add($m.Groups['name'].Value) }
        }
    }
    $smartPtr = [regex]'std::(?<kind>shared_ptr|weak_ptr|unique_ptr)<\s*(?<ns>(?:\w+::)*)(?<name>\w+)\s*>'
    $aliasOf = @{ shared_ptr = 'SPtr'; weak_ptr = 'WPtr'; unique_ptr = 'UPtr' }
    $aliasCount = 0
    foreach ($file in $aliasFiles) {
        $rel = Get-RelativePath $file.FullName
        $lines = $fileLines[$file.FullName]
        for ($i = 0; $i -lt $lines.Length; $i++) {
            $line = $lines[$i]
            if ($line -match '//\s*alias-ok:' -or $line -match '\busing\s+(SPtr|WPtr|UPtr)\s*=') { continue }
            $code = $line -replace '//.*$', ''
            foreach ($m in $smartPtr.Matches($code)) {
                if ($m.Groups['ns'].Value -like 'std::*') { continue }
                $name = $m.Groups['name'].Value
                if (-not $ourTypes.Contains($name)) { continue }
                $alias = $m.Groups['ns'].Value + $name + '::' + $aliasOf[$m.Groups['kind'].Value]
                $violations.Add([pscustomobject]@{ Lang = 'C++'; Rule = 'smart-ptr-alias'; File = $rel
                    Line = $i + 1; Col = $m.Index + 1; Message = "$($m.Value) 대신 $alias (클래스 안에 별칭을 두고 밖에서는 별칭만)" })
                $aliasCount++
            }
        }
    }
    Write-Output "스마트 포인터 별칭 검사: 파일 $($aliasFiles.Count)개, 우리 타입 $($ourTypes.Count)개, 위반 $($aliasCount)개"
    Write-Output ("C++ 검사 {0:N0}초" -f ((Get-Date) - $cppStarted).TotalSeconds)
}

# ---------------------------------------------------------------- C#
if (-not $SkipCs) {
    Write-Output '== C# (dotnet format style)'
    $csStarted = Get-Date
    $csDir = Join-Path $outDir 'cs'
    if (Test-Path $csDir) { Remove-Item -Recurse -Force $csDir }
    New-Item -ItemType Directory -Force $csDir | Out-Null
    # 심각도는 .editorconfig 의 suggestion(= info). 빌드는 IDE 규칙을 돌리지 않으므로(EnforceCodeStyleInBuild 꺼짐) 경고가 생기지 않는다.
    # StressBot·ClientTests 는 클라이언트 Net 코드를 링크하므로 같은 위반이 여러 번 나온다 -- 파일·줄·칸·규칙으로 하나만 센다.
    $rules = @('IDE0007', 'IDE0008', 'IDE0044', 'IDE0250', 'IDE0251')
    $csProjects = @('Src\Client\GameClient.csproj', 'Tools\StressBot\StressBot.csproj', 'Tools\ClientTests\ClientTests.csproj', 'Tools\CodeGen\CodeGen.csproj')
    $keys = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::OrdinalIgnoreCase)
    $ErrorActionPreference = 'Continue'
    foreach ($project in $csProjects) {
        $name = [System.IO.Path]::GetFileNameWithoutExtension($project)
        $reportPath = Join-Path $csDir "$name.json"
        $out = & dotnet format style $project --verify-no-changes --severity info --diagnostics $rules --report $reportPath -v:q 2>&1 | Out-String
        # 0 = 위반 없음, 2 = 위반 있음(--verify-no-changes). 그 밖은 도구 실패.
        if ($LASTEXITCODE -ne 0 -and $LASTEXITCODE -ne 2) {
            $toolFailed = $true
            Write-Output $out.Trim(); Write-Output "check-style: dotnet format $project 실패(종료 코드 $LASTEXITCODE)"; continue
        }
        if (-not (Test-Path $reportPath)) { continue }
        # PowerShell 5.1 의 ConvertFrom-Json 은 빈 배열 "[]" 을 원소 하나(빈 배열)로 내놓는다 -- 파일 경로가 없는 항목은 건너뛴다.
        foreach ($document in @(Get-Content $reportPath -Raw -Encoding UTF8 | ConvertFrom-Json | ForEach-Object { $_ })) {
            if (-not $document.FilePath) { continue }
            $rel = Get-RelativePath $document.FilePath
            if (Test-GeneratedPath $rel) { continue }
            foreach ($change in @($document.FileChanges)) {
                if (-not $keys.Add("$rel|$($change.LineNumber)|$($change.CharNumber)|$($change.DiagnosticId)")) { continue }
                $violations.Add([pscustomobject]@{ Lang = 'C#'; Rule = $change.DiagnosticId; File = $rel
                    Line = [int]$change.LineNumber; Col = [int]$change.CharNumber; Message = $change.FormatDescription })
            }
        }
    }
    $ErrorActionPreference = 'Stop'
    Write-Output ("C# 검사 {0:N0}초" -f ((Get-Date) - $csStarted).TotalSeconds)
}

# ---------------------------------------------------------------- 보고
$summary = New-Object System.Collections.Generic.List[string]
foreach ($lang in @('C++', 'C#')) {
    if (($lang -eq 'C++' -and $SkipCpp) -or ($lang -eq 'C#' -and $SkipCs)) { continue }
    $mine = @($violations | Where-Object { $_.Lang -eq $lang })
    $fileName = if ($lang -eq 'C++') { 'cpp-violations.txt' } else { 'cs-violations.txt' }
    $lines = @($mine | Sort-Object File, Line, Col | ForEach-Object { "$($_.File):$($_.Line):$($_.Col): [$($_.Rule)] $($_.Message)" })
    [System.IO.File]::WriteAllLines((Join-Path $outDir $fileName), [string[]]$lines, $utf8)

    $summary.Add("== $lang 위반 $($mine.Count)개 (목록 .style/$fileName)")
    foreach ($group in @($mine | Group-Object Rule | Sort-Object Count -Descending)) {
        $summary.Add(("  {0,-45} {1,5}개, 파일 {2}개" -f $group.Name, $group.Count, @($group.Group | Group-Object File).Count))
    }
    if ($mine.Count -eq 0) { continue }
    $summary.Add('  위반이 많은 파일:')
    foreach ($group in @($mine | Group-Object File | Sort-Object Count -Descending | Select-Object -First 10)) {
        $summary.Add(("    {0,5}  {1}" -f $group.Count, $group.Name))
    }
}
# 규칙별 파일 목록(전부)은 파일에만.
$detail = New-Object System.Collections.Generic.List[string]
foreach ($group in @($violations | Group-Object Lang, Rule | Sort-Object Name)) {
    $detail.Add("== $($group.Name) : $($group.Count)개")
    foreach ($fileGroup in @($group.Group | Group-Object File | Sort-Object Count -Descending)) {
        $detail.Add(("  {0,5}  {1}" -f $fileGroup.Count, $fileGroup.Name))
    }
}
[System.IO.File]::WriteAllLines((Join-Path $outDir 'summary.txt'), [string[]](@($summary) + @($detail)), $utf8)
$summary | ForEach-Object { Write-Output $_ }
Write-Output ("check-style: 위반 {0}개, {1:N0}초 (규칙별 파일 목록 .style/summary.txt)" -f $violations.Count, ((Get-Date) - $started).TotalSeconds)

if ($toolFailed) { exit 2 }
if ($Strict -and $violations.Count -gt 0) { exit 1 }
exit 0
