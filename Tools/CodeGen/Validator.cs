using System.Text.RegularExpressions;

namespace CodeGen;

/// <summary>
/// 틀린 것을 모두 모아 돌려준다(하나라도 있으면 아무 파일도 쓰지 않는다).
/// </summary>
public static partial class Validator
{
    [GeneratedRegex(@"\{([^{}]*)\}")]
    public static partial Regex ExprRef();

    /// <param name="intValues">정수 상수 이름 → 값(식이면 생성기가 계산한 값).</param>
    /// <param name="wire">오류가 있으면 쓰지 않는다.</param>
    public static List<string> Validate(IReadOnlyList<SchemaFile> files,
        out IReadOnlyDictionary<string, Int64> intValues, out WireModel wire,
                                        out DataModel data) =>
        new ValidationContext().Run(files, out intValues, out wire, out data);
}
