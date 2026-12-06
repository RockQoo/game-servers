using System.Text;
using CodeGen;

// Schema/*.yml → Server/Common/Gen/*.h(C++), Client/Scripts/Net/Gen/*.cs(C#).
//   (인자 없음)   만든다. Gen 폴더에 원본에 없는 파일은 지우고, 내용이 바뀐 파일만 다시 쓴다(안 바뀐 헤더는 시각도 그대로라
//                 C++ 이 통째로 다시 빌드되지 않는다). 결과는 "폴더를 비우고 다시 쓴 것"과 같다.
//   --check       쓰지 않고, 지금 Gen 폴더가 다시 만든 결과와 바이트까지 같은지만 본다(QA). 다르면 종료 코드 1
//   --self-test   Tools/CodeGen/SelfTest/*.yml(일부러 틀린 원본)이 기대한 오류로 막히는지 본다(QA)
//   --root <dir>  저장소 루트(기본: 현재 폴더에서 위로 Schema/ 와 Directory.Build.props 가 있는 곳)
// yml 이 틀리면 파일:줄과 항목을 찍고 아무것도 쓰지 않은 채 종료 코드 1.

Console.OutputEncoding = new UTF8Encoding(false);

var check = args.Contains("--check");
var selfTest = args.Contains("--self-test");
var rootIndex = Array.IndexOf(args, "--root");
var root = rootIndex >= 0 && rootIndex + 1 < args.Length ? Path.GetFullPath(args[rootIndex + 1]) : FindRoot();
if (root is null)
{
    Console.Error.WriteLine("codegen: 저장소 루트(Schema/ 와 Directory.Build.props 가 있는 폴더)를 찾지 못했다. --root 로 준다");
    return 1;
}

var targets = new Dictionary<string, Target>
{
    ["cpp"] = new("Server/Common/Gen", "Common"),
    ["cs"] = new("Client/Scripts/Net/Gen", "GameClient.Net"),
};

if (selfTest)
{
    return RunSelfTest(root);
}

var schemaDir = Path.Combine(root, "Schema");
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
        if (Directory.Exists(Path.Combine(dir.FullName, "Schema")) && File.Exists(Path.Combine(dir.FullName, "Directory.Build.props")))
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

    errors.AddRange(Validator.Validate(files));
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
        if (file.Enums.Count > 0 || file.Consts.Any(c => c.Cpp))
        {
            outputs[$"{targets["cpp"].Dir}/{file.OutputName}.h"] = Emitter.Cpp(file, targets["cpp"], constFiles);
        }

        var cs = Emitter.Cs(file, targets["cs"], classes, allConsts);
        if (cs.Length > 0)
        {
            outputs[$"{targets["cs"].Dir}/{file.OutputName}.cs"] = cs;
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
        : $"codegen --check: {problems.Count}개 다름 -- scripts/codegen.ps1 로 다시 만든다");
    return problems.Count == 0 ? 0 : 1;
}

// 일부러 틀린 yml 하나씩: 첫 줄 "# expect: <오류 문구 일부>". 그 문구가 든 오류로 막혀야 통과("# expect: ok" 는 오류가 없어야 통과).
static int RunSelfTest(string root)
{
    var dir = Path.Combine(root, "Tools", "CodeGen", "SelfTest");
    var cases = Directory.GetFiles(dir, "*.yml").Order(StringComparer.Ordinal).ToList();
    var failed = 0;
    var targets = new Dictionary<string, Target> { ["cpp"] = new("Gen", "Common"), ["cs"] = new("Gen", "Test") };
    foreach (var path in cases)
    {
        var name = Path.GetFileName(path);
        var expect = File.ReadLines(path).FirstOrDefault()?.Replace("# expect:", "").Trim();
        if (string.IsNullOrEmpty(expect))
        {
            Console.WriteLine($"codegen --self-test: {name} 첫 줄에 '# expect: ...' 가 없다");
            failed++;
            continue;
        }

        var (_, errors) = Build(root, [path], targets);
        if (expect == "ok" ? errors.Count == 0 : errors.Any(error => error.Contains(expect, StringComparison.Ordinal)))
        {
            Console.WriteLine($"codegen --self-test: 통과 {name}");
        }
        else
        {
            Console.WriteLine($"codegen --self-test: 실패 {name} -- '{expect}' 오류를 기대했는데: {(errors.Count == 0 ? "오류 없음" : string.Join(" / ", errors))}");
            failed++;
        }
    }

    Console.WriteLine($"codegen --self-test: {cases.Count}개 중 실패 {failed}");
    return cases.Count > 0 && failed == 0 ? 0 : 1;
}
