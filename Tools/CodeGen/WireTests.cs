using System.Globalization;
using System.Text;

namespace CodeGen;

/// <summary>
/// 언어 간 바이트 테스트. 샘플 값의 와이어 바이트를 **생성기가 직접 계산해**(형식은 서버 <c>Core/Src/Packet/ByteTraits.h</c>) C++ gtest 와
/// C# MSTest 에 같은 기대 바이트로 넣는다: 두 테스트가 각각 "쓰면 이 바이트, 읽어 다시 쓰면 같은 바이트, 한 바이트 모자라면 읽기 실패"를
/// 보므로 두 언어의 직렬화가 같다. 샘플은 결정적이다(필드 순서대로 센 번호에서 만든다).
/// </summary>
public static class WireTests
{
    private sealed record Sample(string Cpp, string Cs, Byte[] Bytes);

    // 샘플 값 만들기(번호 n 에서 결정적으로). 바꾸면 생성 테스트의 기대 바이트가 바뀐다.
    private const Int32 ByteRange = Byte.MaxValue + 1;
    private const float FloatFractionStep = 0.25f;
    private const Int32 FloatFractionSteps = 4;
    private const UInt64 UInt64SampleStep = 10_000_000_019UL;
    private const Int32 OneByteSampleRange = 100;
    private const Int64 TwoByteSampleStep = 257L;
    private const Int32 TwoByteSampleRange = 30_000;
    private const Int64 FourByteSampleStep = 100_003L;
    private const Int64 EightByteSampleStep = 1_000_000_007L;
    private const Int32 EightByteSampleScale = 1000;

    private sealed class Counter
    {
        private Int32 _n;

        public Int32 Next() => ++_n;
    }

    public static string Cpp(SchemaFile file, Target target, WireModel wire)
    {
        var w = new StringBuilder();
        Header(w, file);
        w.Append(
            "// 쓰면 이 바이트 / 이 바이트를 읽어 다시 쓰면 같은 바이트 / 한 바이트 모자라면 읽기 실패 / 고정 크기면 kWireBytes 와 같음(Tests::CheckWireBytes).")
            .Append(Emitter.NewLine);
        w.Append("// 같은 샘플·바이트를 C# 생성 테스트(Tools/ClientTests/Gen)도 본다.").Append(Emitter.NewLine);
        w.Append("#include \"Server/ZoneServer/Tests/WireBytesCheck.h\"").Append(Emitter.NewLine);
        w.Append(Emitter.NewLine);
        w.Append($"#include \"{target.IncludeDir}/{file.OutputName}.h\"").Append(Emitter.NewLine);
        w.Append(Emitter.NewLine);
        w.Append("namespace").Append(Emitter.NewLine).Append('{').Append(Emitter.NewLine);
        w.Append("    using namespace Common;").Append(Emitter.NewLine);
        foreach (var info in file.AllStructs.Select(wire.Info))
        {
            foreach (var name in info.Def.IsTemplate ? info.Def.Ids.Select(id => id.Name) : [info.Name])
            {
                var sample = StructSample(info, wire, new Counter(), isCs: false, cppName: name);
                w.Append(Emitter.NewLine);
                w.Append($"    TEST({file.OutputName}BytesTest, {name})").Append(Emitter.NewLine);
                w.Append("    {").Append(Emitter.NewLine);
                w.Append($"        const auto sample = {sample.Cpp};").Append(Emitter.NewLine);
                w.Append($"        Tests::CheckWireBytes(sample, \"{Convert.ToHexString(sample.Bytes)}\");")
                    .Append(Emitter.NewLine);
                w.Append("    }").Append(Emitter.NewLine);
            }
        }

        w.Append('}').Append(Emitter.NewLine);
        return w.ToString();
    }

    public static string Cs(SchemaFile file, WireModel wire)
    {
        var w = new StringBuilder();
        Header(w, file);
        w.Append("// 쓰면 이 바이트 / 이 바이트를 읽어 다시 쓰면 같은 바이트 / 한 바이트 모자라면 읽기 실패 / 크기 계산이 맞음(PacketBytes.Check).")
            .Append(Emitter.NewLine);
        w.Append("// 같은 샘플·바이트를 C++ 생성 테스트(Src/Server/ZoneServer/Tests/Gen)도 본다.").Append(Emitter.NewLine);
        w.Append("using GameClient.Net;").Append(Emitter.NewLine);
        w.Append(Emitter.NewLine);
        w.Append("namespace ClientTests;").Append(Emitter.NewLine);
        w.Append(Emitter.NewLine);
        w.Append("[TestClass]").Append(Emitter.NewLine);
        w.Append($"public sealed class {file.OutputName}BytesTests").Append(Emitter.NewLine);
        w.Append('{').Append(Emitter.NewLine);
        var isFirst = true;
        foreach (var info in file.AllStructs.Where(s => s.CsName is not null).Select(wire.Info))
        {
            var sample = StructSample(info, wire, new Counter(), isCs: true, cppName: info.Name);
            if (!isFirst)
            {
                w.Append(Emitter.NewLine);
            }

            isFirst = false;
            w.Append("    [TestMethod]").Append(Emitter.NewLine);
            w.Append($"    public void {info.CsName}() =>").Append(Emitter.NewLine);
            w.Append($"        PacketBytes.Check({sample.Cs}, \"{Convert.ToHexString(sample.Bytes)}\");")
                .Append(Emitter.NewLine);
        }

        w.Append('}').Append(Emitter.NewLine);
        return w.ToString();
    }

    private static void Header(StringBuilder w, SchemaFile file)
    {
        w.Append($"// 자동 생성 — 고치지 말 것, 원본: {file.RelPath}").Append(Emitter.NewLine);
        w.Append("// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).").Append(Emitter.NewLine);
        w.Append("// 언어 간 바이트 테스트: 구조체·패킷마다 생성기가 고른 샘플 값과 생성기가 계산한 기대 바이트(16진).").Append(Emitter.NewLine);
    }

    private static Sample StructSample(StructInfo info, WireModel wire, Counter counter, bool isCs, string cppName)
    {
        var bytes = new List<Byte>();
        var cppArgs = new List<string>();
        var csArgs = new List<string>();
        foreach (var field in info.Fields)
        {
            var sample = Of(field.Type, field.Def.Max, wire, counter, isCs);
            bytes.AddRange(sample.Bytes);
            cppArgs.Add($".{field.Def.Name} = {sample.Cpp}");
            csArgs.Add(sample.Cs);
        }

        return new Sample($"{cppName}{{{string.Join(", ", cppArgs)}}}",
            $"new {Emitter.CsContainer}.{info.CsName}({string.Join(", ", csArgs)})", [.. bytes]);
    }

    private static Sample Of(WireTypeBase type, Int64? max, WireModel wire, Counter counter, bool isCs)
    {
        switch (type)
        {
            case PrimWire p:
                return Prim(p, counter.Next());
            case IdWire id:
                {
                    var value = Prim(id.Prim, counter.Next());
                    return value with { Cpp = $"{id.Def.Name}{{{value.Cpp}}}" };
                }
            case EnumWire e:
                {
                    var n = counter.Next();
                    var values =
                        e.Def.Groups.Where(g => !isCs || g.IsInCs).SelectMany(g => g.Values)
                            .Where(v => !isCs || v.IsInCs).ToList();
                    var nonZeroValues = values.Where(v => v.Value != 0).ToList();
                    var poolValues = nonZeroValues.Count > 0 ? nonZeroValues : values;
                    var pick = poolValues[n % poolValues.Count];
                    return new Sample($"{e.Def.Name}::{pick.Name}", $"{e.Def.CsName}.{pick.Name}",
                        Le(pick.Value, e.Prim.Size));
                }
            case StringWire:
                {
                    var text = $"가{counter.Next()}";
                    var utf8Bytes = Encoding.UTF8.GetBytes(text);
                    return new Sample($"\"{text}\"", $"\"{text}\"", [.. Le(utf8Bytes.Length, 2), .. utf8Bytes]);
                }
            case BytesWire:
                {
                    var n = counter.Next();
                    Byte[] data = [(Byte)(n % ByteRange), (Byte)((n + 1) % ByteRange), (Byte)((n + 2) % ByteRange)];
                    return new Sample($"{{{string.Join(", ", data.Select(b => $"std::byte{{0x{b:X2}}}"))}}}",
                        $"new byte[] {{ " +
                        $"{string.Join(", ", data.Select(b => b.ToString(CultureInfo.InvariantCulture)))} }}",
                        [.. Le(data.Length, 2), .. data]);
                }
            case StructWire s:
                return StructSample(s.Info, wire, counter, isCs, s.Info.Name);
            case ListWire list:
                {
                    var count = (Int32)Math.Min(2, max ?? 2);
                    var items = Enumerable.Range(0, count)
                        .Select(_ => Of(list.Element, null, wire, counter, isCs)).ToList();
                    var bytes = Le(count, 2).Concat(items.SelectMany(i => i.Bytes)).ToArray();
                    return new Sample($"{{{string.Join(", ", items.Select(i => i.Cpp))}}}",
                        $"new {Emitter.CsType(list.Element)}[] {{ {string.Join(", ", items.Select(i => i.Cs))} }}",
                        bytes);
                }
            default:
                throw new InvalidOperationException(type.ToString());
        }
    }

    // 번호 n 에서 그 타입의 값 하나. 부호 있는 정수는 홀수 번째가 음수, 여러 바이트 타입은 바이트마다 다른 값이 나오게 큰 수를 쓴다.
    private static Sample Prim(PrimWire p, Int32 n)
    {
        var isNegative = p.IsSigned && n % 2 == 1;
        switch (p.Name)
        {
            case "bool":
                return new Sample("true", "true", [1]);
            case "float":
                {
                    var value = (isNegative ? -1f : 1f) * (n + (FloatFractionStep * (n % FloatFractionSteps)));
                    var text = value.ToString("R", CultureInfo.InvariantCulture);
                    if (!text.Contains('.') && !text.Contains('E'))
                    {
                        text += ".0";
                    }

                    return new Sample(text + "f", text + "f",
                        Le(BitConverter.SingleToInt32Bits(value), sizeof(Single)));
                }
            case "uint64":
                {
                    var value = ((UInt64)n * UInt64SampleStep) + 1;
                    return new Sample($"{value}ULL", $"{value}UL", BitConverter.GetBytes(value));
                }
        }

        var magnitude = p.Size switch
        {
            1 => (n % OneByteSampleRange) + 1,
            2 => ((n * TwoByteSampleStep) % TwoByteSampleRange) + 1,
            sizeof(Int32) => (n * FourByteSampleStep) + 1,
            _ => (n * EightByteSampleStep * EightByteSampleScale) + 1,
        };
        var number = isNegative ? -magnitude : magnitude;
        var digits = number.ToString(CultureInfo.InvariantCulture);
        var csText = p.Name switch
        {
            "int8" => $"(sbyte){digits}",
            "uint8" => $"(byte){digits}",
            "int16" => $"(short){digits}",
            "uint16" => $"(ushort){digits}",
            "uint32" => $"{digits}u",
            "int64" => $"{digits}L",
            _ => digits,
        };
        return new Sample(digits, csText, Le(number, p.Size));
    }

    private static Byte[] Le(Int64 value, Int32 size)
    {
        var bytes = new Byte[size];
        for (var i = 0; i < size; i++)
        {
            bytes[i] = (Byte)((UInt64)value >> (i * PrimWire.BitsPerByte));
        }

        return bytes;
    }
}
