using System.Text;
using CodeGen;

// Shared/Schema/*.yml → Src/Server/Common/Gen/*.h(C++), Src/Client/Scripts/Net/Gen/*.cs(C#, 패킷은 client 에 보이는 것만),
//   표(tables)가 있는 yml 은 데이터 테이블 읽기: Src/Server/ZoneServer/Src/Data/Gen/GameData.h·.cpp, Src/Client/Scripts/Net/Gen/GameData.cs.
//   패킷이 있는 yml 은 바이트 테스트도: Src/Server/ZoneServer/Tests/Gen/<이름>BytesTest.cpp(ZoneTests), Tools/ClientTests/Gen/<이름>BytesTests.cs.
//   (인자 없음)   만든다. Gen 폴더에 원본에 없는 파일은 지우고, 내용이 바뀐 파일만 다시 쓴다(안 바뀐 헤더는 시각도 그대로라
//                 C++ 이 통째로 다시 빌드되지 않는다). 결과는 "폴더를 비우고 다시 쓴 것"과 같다.
//   --check       쓰지 않고, 지금 Gen 폴더가 다시 만든 결과와 바이트까지 같은지만 본다(QA). 다르면 종료 코드 1
//   --self-test   Tools/CodeGen/SelfTest 의 사례(yml 하나 또는 yml 여러 개가 든 폴더)가 기대한 오류·출력인지 본다(QA, 형식은 RunSelfTest 위)
//   --root <dir>  저장소 루트(기본: 현재 폴더에서 위로 Shared/Schema/ 와 Directory.Build.props 가 있는 곳)
// yml 이 틀리면 파일:줄과 항목을 찍고 아무것도 쓰지 않은 채 종료 코드 1.

Console.OutputEncoding = new UTF8Encoding(false);

var check = args.Contains("--check");
var selfTest = args.Contains("--self-test");
var rootIndex = Array.IndexOf(args, "--root");
var root = rootIndex >= 0 && rootIndex + 1 < args.Length ? Path.GetFullPath(args[rootIndex + 1]) : FindRoot();
if (root is null)
{
    Console.Error.WriteLine("codegen: 저장소 루트(Shared/Schema/ 와 Directory.Build.props 가 있는 폴더)를 찾지 못했다. --root 로 준다");
    return 1;
}

var targets = new Dictionary<string, Target>
{
    ["cpp"] = new("Src/Server/Common/Gen", "Common"),
    ["cs"] = new("Src/Client/Scripts/Net/Gen", "GameClient.Net"),
    ["cppTest"] = new("Src/Server/ZoneServer/Tests/Gen", "Common"),
    ["csTest"] = new("Tools/ClientTests/Gen", "ClientTests"),
    ["cppData"] = new("Src/Server/ZoneServer/Src/Data/Gen", ""),
};

if (selfTest)
{
    return RunSelfTest(root);
}

var schemaDir = Path.Combine(root, "Shared", "Schema");
var ymlPaths = Directory.GetFiles(schemaDir, "*.yml").Order(StringComparer.Ordinal).ToList();
var (outputs, errors) = Build(root, ymlPaths, targets);
if (errors.Count > 0)
{
    foreach (var error in errors)
    {
        Console.Error.WriteLine($"codegen: {error}");
    }

    Console.Error.WriteLine($"codegen: 오류 {errors.Count}개 -- 아무것도 쓰지 않았다");
    return 1;
}

return check ? Check(root, outputs, targets.Values) : Write(root, outputs, targets.Values);

static string? FindRoot()
{
    for (var dir = new DirectoryInfo(Directory.GetCurrentDirectory()); dir is not null; dir = dir.Parent)
    {
        if (Directory.Exists(Path.Combine(dir.FullName, "Shared", "Schema")) && File.Exists(Path.Combine(dir.FullName, "Directory.Build.props")))
        {
            return dir.FullName;
        }
    }

    return null;
}

static string Rel(string root, string path) => Path.GetRelativePath(root, path).Replace('\\', '/');

// 읽기 → 검사 → 언어마다 출력(상대 경로 → 내용). 오류가 있으면 출력은 비어 있다.
static (SortedDictionary<string, string> Outputs, List<string> Errors) Build(
    string root, IReadOnlyList<string> ymlPaths, IReadOnlyDictionary<string, Target> targets)
{
    var outputs = new SortedDictionary<string, string>(StringComparer.Ordinal);
    var errors = new List<string>();
    var files = new List<SchemaFile>();
    foreach (var path in ymlPaths)
    {
        try
        {
            files.Add(SchemaLoader.Load(path, Rel(root, path)));
        }
        catch (SchemaException e)
        {
            errors.Add(e.Message);
        }
    }

    foreach (var group in files.GroupBy(f => f.OutputName, StringComparer.OrdinalIgnoreCase).Where(g => g.Count() > 1))
    {
        errors.Add($"{string.Join(", ", group.Select(f => f.RelPath))}: 출력 파일 이름({group.Key})이 겹친다");
    }

    errors.AddRange(Validator.Validate(files, out var intValues, out var wire, out var data));
    if (errors.Count > 0)
    {
        return (outputs, errors);
    }

    var constFiles = new Dictionary<string, string>();
    var allConsts = new Dictionary<string, ConstDef>();
    var classes = new Dictionary<string, CsClassDef>();
    foreach (var file in files)
    {
        foreach (var def in file.Consts)
        {
            constFiles.TryAdd(def.Name, file.OutputName);
            allConsts.TryAdd(def.Name, def);
        }

        foreach (var def in file.CsClasses)
        {
            classes.TryAdd(def.Name, def);
        }
    }

    foreach (var file in files)
    {
        if (file.Enums.Count > 0 || file.Consts.Any(c => c.Cpp) || file.Ids.Count > 0 || file.AllStructs.Any())
        {
            outputs[$"{targets["cpp"].Dir}/{file.OutputName}.h"] = Emitter.Cpp(file, targets["cpp"], constFiles, intValues, wire);
        }

        var cs = Emitter.Cs(file, targets["cs"], classes, allConsts, intValues, wire);
        if (cs.Length > 0)
        {
            outputs[$"{targets["cs"].Dir}/{file.OutputName}.cs"] = cs;
        }

        // 언어 간 바이트 테스트: 구조체·패킷마다 생성기가 고른 샘플 값과 그 기대 바이트(C++ gtest, C# MSTest).
        if (file.AllStructs.Any())
        {
            outputs[$"{targets["cppTest"].Dir}/{file.OutputName}BytesTest.cpp"] = WireTests.Cpp(file, targets["cpp"], wire);
        }

        if (file.AllStructs.Any(s => s.CsName is not null))
        {
            outputs[$"{targets["csTest"].Dir}/{file.OutputName}BytesTests.cs"] = WireTests.Cs(file, wire);
        }
    }

    // 데이터 테이블(3단계): 표가 있는 yml 하나 → C++ ZoneServer Data/Gen/GameData.h·.cpp, C# Net/Gen/GameData.cs.
    if (data.File is { } dataFile)
    {
        if (data.Tables.Any(t => t.Def.Cpp is not null))
        {
            outputs[$"{targets["cppData"].Dir}/GameData.h"] = EmitterData.CppHeader(data, dataFile);
            outputs[$"{targets["cppData"].Dir}/GameData.cpp"] = EmitterData.CppSource(data, dataFile);
        }

        if (data.Tables.Any(t => t.Def.Cs is not null))
        {
            outputs[$"{targets["cs"].Dir}/GameData.cs"] = EmitterData.CsFile(data, dataFile);
        }
    }

    return (outputs, errors);
}

// Gen 폴더의 파일 중 생성기 것. Godot 편집기가 .cs 마다 만들 수 있는 *.uid 는 편집기 것이라 빼고 본다(지우지도, 다르다고 하지도
// 않는다). git 에는 .gitignore 가 막는다.
static IEnumerable<string> Existing(string root, Target target)
{
    var dir = Path.Combine(root, target.Dir);
    return Directory.Exists(dir)
        ? Directory.GetFiles(dir, "*", SearchOption.AllDirectories)
            .Where(path => !path.EndsWith(".uid", StringComparison.OrdinalIgnoreCase))
            .Select(path => Rel(root, path))
        : [];
}

static int Write(string root, IReadOnlyDictionary<string, string> outputs, IEnumerable<Target> targets)
{
    var written = 0;
    var removed = 0;
    foreach (var target in targets)
    {
        // 이 폴더는 통째로 생성기 것이다. 엉뚱한 폴더를 비우지 않게 이름을 한 번 더 본다.
        if (Path.GetFileName(target.Dir) != "Gen")
        {
            throw new InvalidOperationException($"생성 폴더 이름이 Gen 이 아니다: {target.Dir}");
        }

        Directory.CreateDirectory(Path.Combine(root, target.Dir));
        foreach (var rel in Existing(root, target).Where(rel => !outputs.ContainsKey(rel)).ToList())
        {
            File.Delete(Path.Combine(root, rel));
            Console.WriteLine($"codegen: 지움 {rel}");
            removed++;
        }

        foreach (var dir in Directory.GetDirectories(Path.Combine(root, target.Dir), "*", SearchOption.AllDirectories)
                     .OrderByDescending(d => d.Length))
        {
            if (!Directory.EnumerateFileSystemEntries(dir).Any())
            {
                Directory.Delete(dir);
            }
        }
    }

    var encoding = new UTF8Encoding(false);
    foreach (var (rel, content) in outputs)
    {
        var path = Path.Combine(root, rel);
        var bytes = encoding.GetBytes(content);
        if (File.Exists(path) && File.ReadAllBytes(path).AsSpan().SequenceEqual(bytes))
        {
            continue;
        }

        Directory.CreateDirectory(Path.GetDirectoryName(path)!);
        File.WriteAllBytes(path, bytes);
        Console.WriteLine($"codegen: 씀 {rel}");
        written++;
    }

    Console.WriteLine($"codegen: 파일 {outputs.Count}개 (새로 씀 {written}, 지움 {removed}, 그대로 {outputs.Count - written})");
    return 0;
}

static int Check(string root, IReadOnlyDictionary<string, string> outputs, IEnumerable<Target> targets)
{
    var encoding = new UTF8Encoding(false);
    var problems = new List<string>();
    foreach (var target in targets)
    {
        problems.AddRange(Existing(root, target).Where(rel => !outputs.ContainsKey(rel)).Select(rel => $"원본에 없는 파일 {rel}"));
    }

    foreach (var (rel, content) in outputs)
    {
        var path = Path.Combine(root, rel);
        if (!File.Exists(path))
        {
            problems.Add($"없는 파일 {rel}");
        }
        else if (!File.ReadAllBytes(path).AsSpan().SequenceEqual(encoding.GetBytes(content)))
        {
            problems.Add($"내용이 다른 파일 {rel}(손으로 고쳤거나 yml 을 고치고 다시 만들지 않았다)");
        }
    }

    foreach (var problem in problems)
    {
        Console.WriteLine($"codegen --check: {problem}");
    }

    Console.WriteLine(problems.Count == 0
        ? $"codegen --check: 생성 파일 {outputs.Count}개가 원본과 같다"
        : $"codegen --check: {problems.Count}개 다름 -- Scripts/codegen.ps1 로 다시 만든다");
    return problems.Count == 0 ? 0 : 1;
}

// 셀프 테스트. 사례 하나 = SelfTest/ 의 yml 파일 하나, 또는 하위 폴더 하나(그 안 yml 전부를 한 번에 Build -- 출력 이름 충돌, 다른 파일
// 상수 참조와 그 #include, csClasses 의 static/instance 불일치처럼 여러 파일에 걸친 검사). 기대는 사례(폴더면 이름순 첫 yml)의
// 맨 앞 '#' 줄들에 적는다.
//   # expect: ok                       오류가 없어야 한다
//   # expect: <파일>:<줄>: <문구>       오류 하나: 위치("파일:줄", 줄이 없는 오류는 "파일" 또는 "파일, 파일")가 같고 그 뒤에 문구가 든다.
//                                      위치의 파일은 사례 폴더 기준(SelfTest/ 또는 SelfTest/<폴더>/ 를 뗀 이름).
//                                      여러 줄이면 오류도 정확히 그만큼이어야 한다(빠진 오류도, 기대하지 않은 오류도 실패).
//   # expect-output: <출력 경로> contains <문구>       오류가 없을 때 그 출력 파일(예: Gen/B.h)에 문구가 있다
//   # expect-output: <출력 경로> not-contains <문구>   없다
static int RunSelfTest(string root)
{
    var dir = Path.Combine(root, "Tools", "CodeGen", "SelfTest");
    var cases = Directory.GetFiles(dir, "*.yml").Select(path => (Name: Path.GetFileName(path), Files: new List<string> { path }))
        .Concat(Directory.GetDirectories(dir).Select(sub => (Name: Path.GetFileName(sub) + "/",
            Files: Directory.GetFiles(sub, "*.yml").Order(StringComparer.Ordinal).ToList())))
        .OrderBy(c => c.Name, StringComparer.Ordinal)
        .ToList();
    var failed = 0;
    var targets = new Dictionary<string, Target>
    {
        ["cpp"] = new("Gen", "Common"), ["cs"] = new("Gen", "Test"), ["cppTest"] = new("Gen", "Common"), ["csTest"] = new("Gen", "Test"),
        ["cppData"] = new("Gen", ""),
    };
    foreach (var (name, files) in cases)
    {
        var problems = SelfTestCase(root, files, targets);
        Console.WriteLine(problems.Count == 0
            ? $"codegen --self-test: 통과 {name}"
            : $"codegen --self-test: 실패 {name} -- {string.Join(" / ", problems)}");
        failed += problems.Count == 0 ? 0 : 1;
    }

    Console.WriteLine($"codegen --self-test: {cases.Count}개 중 실패 {failed}");
    return cases.Count > 0 && failed == 0 ? 0 : 1;
}

static List<string> SelfTestCase(string root, List<string> files, IReadOnlyDictionary<string, Target> targets)
{
    if (files.Count == 0)
    {
        return ["yml 이 없는 사례 폴더"];
    }

    var header = File.ReadLines(files[0]).TakeWhile(line => line.StartsWith('#')).ToList();
    var expects = header.Where(line => line.StartsWith("# expect:", StringComparison.Ordinal))
        .Select(line => line["# expect:".Length..].Trim()).ToList();
    var outputChecks = header.Where(line => line.StartsWith("# expect-output:", StringComparison.Ordinal))
        .Select(line => line["# expect-output:".Length..].Trim()).ToList();
    if (expects.Count == 0)
    {
        return ["맨 앞에 '# expect: ...' 줄이 없다"];
    }

    var expectOk = expects.Count == 1 && expects[0] == "ok";
    if (!expectOk && expects.Contains("ok"))
    {
        return ["'# expect: ok' 는 다른 expect 와 같이 쓰지 않는다"];
    }

    var (outputs, errors) = Build(root, files, targets);
    // 사례 폴더 경로를 떼어 "파일:줄: 문구" 로 맞춘다(처음 나온 곳 안내 같은 메시지 안 경로도 같이).
    var prefix = Rel(root, Path.GetDirectoryName(files[0])!) + "/";
    var actual = errors.Select(error => error.Replace(prefix, "", StringComparison.Ordinal)).ToList();
    var problems = new List<string>();
    if (expectOk)
    {
        if (actual.Count > 0)
        {
            problems.Add($"오류가 없어야 하는데: {string.Join(" / ", actual)}");
        }
    }
    else
    {
        var unmatched = new List<string>(actual);
        foreach (var expect in expects)
        {
            var (expectWhere, expectText) = SplitWhere(expect);
            var hit = unmatched.FindIndex(error =>
            {
                var (where, text) = SplitWhere(error);
                return where == expectWhere && expectText.Length > 0 && text.Contains(expectText, StringComparison.Ordinal);
            });
            if (hit < 0)
            {
                problems.Add($"기대한 오류가 없다: '{expect}'");
            }
            else
            {
                unmatched.RemoveAt(hit);
            }
        }

        problems.AddRange(unmatched.Select(error => $"기대하지 않은 오류: '{error}'"));
        if (problems.Count > 0 && actual.Count > 0)
        {
            problems.Add($"실제 오류 전부: {string.Join(" / ", actual)}");
        }
    }

    foreach (var check in outputChecks)
    {
        var match = System.Text.RegularExpressions.Regex.Match(check, @"^(\S+) (contains|not-contains) (.+)$");
        if (!match.Success)
        {
            problems.Add($"expect-output 형식이 틀렸다: '{check}'");
            continue;
        }

        var (path, mode, text) = (match.Groups[1].Value, match.Groups[2].Value, match.Groups[3].Value);
        if (!outputs.TryGetValue(path, out var content))
        {
            problems.Add($"출력 {path} 이 없다(만든 것: {string.Join(", ", outputs.Keys)})");
        }
        else if (content.Contains(text, StringComparison.Ordinal) != (mode == "contains"))
        {
            problems.Add($"출력 {path} 에 '{text}' 이 {(mode == "contains" ? "없다" : "있다")}");
        }
    }

    return problems;

    // "위치: 문구" -- 위치는 첫 ": " 앞(파일:줄, 파일, "파일, 파일").
    static (string Where, string Text) SplitWhere(string message)
    {
        var at = message.IndexOf(": ", StringComparison.Ordinal);
        return at < 0 ? (message, "") : (message[..at], message[(at + 2)..]);
    }
}
