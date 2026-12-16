using System.Globalization;

namespace CodeGen;

/// <summary>
/// 정수 상수 식을 생성기가 직접 계산해 **그 값을 리터럴로 내고 식은 주석으로만 남긴다**. 식을 그대로 내면 피연산자 타입(size_t·
/// 부호 없는 타입의 감싸기, C# 은 size 가 int), 리터럴 뜻(0x80000000 의 타입), StrongId 연산 여부가 언어마다 달라 값이 갈린다.
/// 계산은 64비트 정수, / 와 % 는 두 언어처럼 0 쪽으로 자른다. 중간 값도 밑 타입 범위 안이어야 하고 앞자리 0 인 여러 자리 10진(C++ 8진)은
/// 받지 않는다: 주석으로 남는 식을 어느 언어로 읽어도 같은 값이게.
/// </summary>
public static class IntExpr
{
    public readonly record struct Result(Int64? Value, string? Error);

    /// <param name="lookup">이름 → 값. null 이면 그 상수는 값이 없다(앞에서 이미 오류) -- 그때는 오류 없이 값도 없이 끝낸다.</param>
    public static Result Evaluate(string expr, Func<string, Int64?> lookup, TypeInfo type)
    {
        var parser = new Parser(expr, lookup, type);
        try
        {
            var value = parser.ParseAll();
            return new Result(value, null);
        }
        catch (MissingValue)
        {
            return new Result(null, null);
        }
        catch (FormatException e)
        {
            return new Result(null, e.Message);
        }
    }

    private sealed class MissingValue : Exception;

    private sealed class Parser(string text, Func<string, Int64?> lookup, TypeInfo type)
    {
        private Int32 _pos;

        public Int64 ParseAll()
        {
            var value = ParseSum();
            SkipSpace();
            if (_pos < text.Length)
            {
                throw new FormatException($"정수 식을 계산할 수 없다({text}, {_pos + 1}번째 글자 '{text[_pos]}')");
            }

            return value;
        }

        private Int64 ParseSum()
        {
            var value = ParseProduct();
            while (true)
            {
                SkipSpace();
                if (TryEat('+'))
                {
                    value = Check(Apply(value, ParseProduct(), (a, b) => checked(a + b)));
                }
                else if (TryEat('-'))
                {
                    value = Check(Apply(value, ParseProduct(), (a, b) => checked(a - b)));
                }
                else
                {
                    return value;
                }
            }
        }

        private Int64 ParseProduct()
        {
            var value = ParseUnary();
            while (true)
            {
                SkipSpace();
                if (TryEat('*'))
                {
                    value = Check(Apply(value, ParseUnary(), (a, b) => checked(a * b)));
                }
                else if (IsNext('/') || IsNext('%'))
                {
                    var isMod = text[_pos++] == '%';
                    var divisor = ParseUnary();
                    if (divisor == 0)
                    {
                        throw new FormatException($"식이 0 으로 나눈다({text})");
                    }

                    value = Check(isMod ? value % divisor : value / divisor);
                }
                else
                {
                    return value;
                }
            }
        }

        private Int64 ParseUnary()
        {
            SkipSpace();
            return TryEat('-') ? Check(Apply(0, ParseUnary(), (a, b) => checked(a - b))) : ParsePrimary();
        }

        private Int64 ParsePrimary()
        {
            SkipSpace();
            if (TryEat('('))
            {
                var value = ParseSum();
                SkipSpace();
                if (!TryEat(')'))
                {
                    throw new FormatException($"정수 식의 괄호가 닫히지 않았다({text})");
                }

                return value;
            }

            if (TryEat('{'))
            {
                var end = text.IndexOf('}', _pos);
                if (end < 0)
                {
                    throw new FormatException($"정수 식의 {{ 가 닫히지 않았다({text})");
                }

                var name = text[_pos..end];
                _pos = end + 1;
                return lookup(name) ?? throw new MissingValue();
            }

            var start = _pos;
            if (_pos + 1 < text.Length && text[_pos] == '0' && (text[_pos + 1] == 'x' || text[_pos + 1] == 'X'))
            {
                _pos += 2;
                var hexStart = _pos;
                while (_pos < text.Length && Uri.IsHexDigit(text[_pos]))
                {
                    _pos++;
                }

                if (_pos > hexStart
                    && Int64.TryParse(text[hexStart.._pos], NumberStyles.AllowHexSpecifier,
                        CultureInfo.InvariantCulture, out var hex)
                    && !IsIdentChar())
                {
                    return Check(hex);
                }
            }
            else
            {
                while (_pos < text.Length && char.IsAsciiDigit(text[_pos]))
                {
                    _pos++;
                }

                if (_pos > start
                    && Int64.TryParse(text[start.._pos], NumberStyles.None, CultureInfo.InvariantCulture,
                        out var number)
                    && !IsIdentChar())
                {
                    if (_pos - start > 1 && text[start] == '0')
                    {
                        throw new FormatException(
                            $"정수 식의 {text[start.._pos]} 은 앞자리가 0 이다(C++ 은 8진수로, C# 은 10진수로 읽는다, {text})");
                    }

                    return Check(number);
                }
            }

            throw new FormatException($"정수 식을 계산할 수 없다({text}, {start + 1}번째 글자부터) -- 정수·{{이름}}·+ - * / % ( ) 만 쓴다");
        }

        // 숫자 바로 뒤 글자(접미사 u·L·f, 소수점)는 받지 않는다 -- 두 언어 뜻이 다를 수 있다.
        private bool IsIdentChar() =>
            _pos < text.Length && (char.IsAsciiLetterOrDigit(text[_pos]) || text[_pos] is '_' or '.');

        private Int64 Apply(Int64 a, Int64 b, Func<Int64, Int64, Int64> op)
        {
            try
            {
                return op(a, b);
            }
            catch (OverflowException)
            {
                throw new FormatException($"식의 값이 64비트를 넘는다({text})");
            }
        }

        private Int64 Check(Int64 value) => value < type.Min || value > type.Max
            ? throw new FormatException($"식의 값 {value} 이 {type.Name} 범위({type.Min} ~ {type.Max}) 밖이다(중간 계산 포함, {text})")
            : value;

        private void SkipSpace()
        {
            while (_pos < text.Length && text[_pos] == ' ')
            {
                _pos++;
            }
        }

        private bool IsNext(char c) => _pos < text.Length && text[_pos] == c;

        private bool TryEat(char c)
        {
            if (!IsNext(c))
            {
                return false;
            }

            _pos++;
            return true;
        }
    }
}
