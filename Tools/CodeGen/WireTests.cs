using System.Globalization;
using System.Text;

namespace CodeGen;

/// <summary>
/// 언어 간 바이트 테스트를 만든다. 구조체·패킷마다 생성기가 샘플 값을 고르고 **그 값의 와이어 바이트를 생성기가 직접 계산해**(형식은 서버
/// <c>Core/Src/Packet/ByteTraits.h</c>) C++ gtest(<c>Src/Server/ZoneServer/Tests/Gen</c>, ZoneTests)와 C# MSTest(<c>Tools/ClientTests/Gen</c>)에 같은
/// 샘플·같은 기대 바이트로 넣는다. 두 테스트가 각각 "쓰면 이 바이트, 이 바이트를 읽어 다시 쓰면 같은 바이트, 한 바이트 모자라면 읽기 실패"를
/// 보므로 두 언어의 직렬화가 같다. 패킷을 yml 에 더하면 테스트도 저절로 생긴다.
/// 샘플은 결정적이다(필드 순서대로 센 번호에서 값을 만든다 -- 부호 있는 정수는 번갈아 음수, 문자열은 한글 섞어 UTF-8, 목록은 원소 2개).
/// </summary>
public static class WireTests
{
    private sealed record Sample(string Cpp, string Cs, byte[] Bytes);

    private sealed class Counter
    {
        private int _n;

        public int Next() => ++_n;
    }

    public static string Cpp(SchemaFile file, Target target, WireModel wire)
    {
        var w = new StringBuilder();
        Header(w, file);
        w.Append("// 쓰면 이 바이트 / 이 바이트를 읽어 다시 쓰면 같은 바이트 / 한 바이트 모자라면 읽기 실패 / 고정 크기면 kWireBytes 와 같음(Tests::CheckWireBytes).").Append(Emitter.NewLine);
        w.Append("// 같은 샘플·바이트를 C# 생성 테스트(Tools/ClientTests/Gen)도 본다.").Append(Emitter.NewLine);
        w.Append("#include \"Server/ZoneServer/Tests/WireBytesCheck.h\"").Append(Emitter.NewLine);
        w.Append(Emitter.NewLine);
        w.Append($"#include \"{target.IncludeDir}/{file.OutputName}.h\"").Append(Emitter.NewLine);
        w.Append(Emitter.NewLine);
        w.Append("namespace").Append(Emitter.NewLine).Append('{').Append(Emitter.NewLine);
        w.Append("    using namespace Common;").Append(Emitter.NewLine);
        foreach (var info in file.AllStructs.Select(wire.Info))
        {
            foreach (var name in info.Def.Template ? info.Def.Ids.Select(id => id.Name) : [info.Name])
            {
                var sample = StructSample(info, wire, new Counter(), cs: false, cppName: name);
                w.Append(Emitter.NewLine);
                w.Append($"    TEST({file.OutputName}BytesTest, {name})").Append(Emitter.NewLine);
                w.Append("    {").Append(Emitter.NewLine);
                w.Append($"        const auto sample = {sample.Cpp};").Append(Emitter.NewLine);
                w.Append($"        Tests::CheckWireBytes(sample, \"{Convert.ToHexString(sample.Bytes)}\");").Append(Emitter.NewLine);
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
        w.Append("// 쓰면 이 바이트 / 이 바이트를 읽어 다시 쓰면 같은 바이트 / 한 바이트 모자라면 읽기 실패 / 크기 계산이 맞음(PacketBytes.Check).").Append(Emitter.NewLine);
        w.Append("// 같은 샘플·바이트를 C++ 생성 테스트(Src/Server/ZoneServer/Tests/Gen)도 본다.").Append(Emitter.NewLine);
        w.Append("using GameClient.Net;").Append(Emitter.NewLine);
        w.Append(Emitter.NewLine);
        w.Append("namespace ClientTests;").Append(Emitter.NewLine);
        w.Append(Emitter.NewLine);
        w.Append("[TestClass]").Append(Emitter.NewLine);
        w.Append($"public sealed class {file.OutputName}BytesTests").Append(Emitter.NewLine);
        w.Append('{').Append(Emitter.NewLine);
        var first = true;
        foreach (var info in file.AllStructs.Where(s => s.CsName is not null).Select(wire.Info))
        {
            var sample = StructSample(info, wire, new Counter(), cs: true, cppName: info.Name);
            if (!first)
            {
                w.Append(Emitter.NewLine);
            }

            first = false;
            w.Append("    [TestMethod]").Append(Emitter.NewLine);
            w.Append($"    public void {info.CsName}() =>").Append(Emitter.NewLine);
            w.Append($"        PacketBytes.Check({sample.Cs}, \"{Convert.ToHexString(sample.Bytes)}\");").Append(Emitter.NewLine);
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

    private static Sample StructSample(StructInfo info, WireModel wire, Counter counter, bool cs, string cppName)
    {
        var bytes = new List<byte>();
        var cpp = new List<string>();
        var csArgs = new List<string>();
        foreach (var field in info.Fields)
        {
            var sample = Of(field.Type, field.Def.Max, wire, counter, cs);
            bytes.AddRange(sample.Bytes);
            cpp.Add($".{field.Def.Name} = {sample.Cpp}");
            csArgs.Add(sample.Cs);
        }

        return new Sample($"{cppName}{{{string.Join(", ", cpp)}}}", $"new {Emitter.CsContainer}.{info.CsName}({string.Join(", ", csArgs)})", [.. bytes]);
    }

    private static Sample Of(WireType type, long? max, WireModel wire, Counter counter, bool cs)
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
                var values = e.Def.Groups.Where(g => !cs || g.Cs).SelectMany(g => g.Values).Where(v => !v.Alias && (!cs || v.Cs)).ToList();
                var nonZero = values.Where(v => v.Value != 0).ToList();
                var pool = nonZero.Count > 0 ? nonZero : values;
                var pick = pool[n % pool.Count];
                return new Sample($"{e.Def.Name}::{pick.Name}", $"{e.Def.CsName}.{pick.Name}", Le(pick.Value, e.Prim.Size));
            }
            case StringWire:
            {
                var text = $"가{counter.Next()}";
                var utf8 = Encoding.UTF8.GetBytes(text);
                return new Sample($"\"{text}\"", $"\"{text}\"", [.. Le(utf8.Length, 2), .. utf8]);
            }
            case BytesWire:
            {
                var n = counter.Next();
                byte[] data = [(byte)(n % 256), (byte)((n + 1) % 256), (byte)((n + 2) % 256)];
                return new Sample($"{{{string.Join(", ", data.Select(b => $"std::byte{{0x{b:X2}}}"))}}}",
                    $"new byte[] {{ {string.Join(", ", data.Select(b => b.ToString(CultureInfo.InvariantCulture)))} }}", [.. Le(data.Length, 2), .. data]);
            }
            case StructWire s:
                return StructSample(s.Info, wire, counter, cs, s.Info.Name);
            case ListWire list:
            {
                var count = (int)Math.Min(2, max ?? 2);
                var items = Enumerable.Range(0, count).Select(_ => Of(list.Element, null, wire, counter, cs)).ToList();
                var bytes = Le(count, 2).Concat(items.SelectMany(i => i.Bytes)).ToArray();
                return new Sample($"{{{string.Join(", ", items.Select(i => i.Cpp))}}}",
                    $"new {Emitter.CsType(list.Element)}[] {{ {string.Join(", ", items.Select(i => i.Cs))} }}", bytes);
            }
            default:
                throw new InvalidOperationException(type.ToString());
        }
    }

    // 번호 n 에서 그 타입의 값 하나. 부호 있는 정수는 홀수 번째가 음수, 여러 바이트 타입은 바이트마다 다른 값이 나오게 큰 수를 쓴다.
    private static Sample Prim(PrimWire p, int n)
    {
        var negative = p.Signed && n % 2 == 1;
        switch (p.Name)
        {
            case "bool":
                return new Sample("true", "true", [1]);
            case "float":
            {
                var value = (negative ? -1f : 1f) * (n + (0.25f * (n % 4)));
                var text = value.ToString("R", CultureInfo.InvariantCulture);
                if (!text.Contains('.') && !text.Contains('E'))
                {
                    text += ".0";
                }

                return new Sample(text + "f", text + "f", Le(BitConverter.SingleToInt32Bits(value), 4));
            }
            case "uint64":
            {
                var value = ((ulong)n * 10_000_000_019UL) + 1;
                return new Sample($"{value}ULL", $"{value}UL", BitConverter.GetBytes(value));
            }
        }

        var magnitude = p.Size switch
        {
            1 => (n % 100) + 1,
            2 => ((n * 257L) % 30_000) + 1,
            4 => (n * 100_003L) + 1,
            _ => (n * 1_000_000_007L * 1000) + 1,
        };
        var number = negative ? -magnitude : magnitude;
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

    private static byte[] Le(long value, int size)
    {
        var bytes = new byte[size];
        for (var i = 0; i < size; i++)
        {
            bytes[i] = (byte)((ulong)value >> (i * 8));
        }

        return bytes;
    }
}
