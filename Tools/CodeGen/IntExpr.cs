using System.Globalization;

namespace CodeGen;

/// <summary>
/// 정수 상수 식(expr)을 생성기가 직접 계산한다. 정수(10진, 0x16진), {이름}(앞에 나온 정수 상수), + - * / % ( ), 단항 - 만 받는다.
/// 계산 결과뿐 아니라 **중간 값도** 상수의 밑 타입 범위 안이어야 한다 -- C++ 은 size_t 같은 부호 없는 타입에서 음수 중간 값을 조용히
/// 감싸고(그 뒤 / % 는 다른 값이 된다) C# int 는 음수 그대로라, 범위 밖 값이 한 번이라도 나오면 두 언어 값이 갈릴 수 있다.
/// / 와 % 는 두 언어 모두 0 쪽으로 자르고 나머지 부호가 나뉘는 수를 따르므로 같은 값이다.
/// </summary>
public static class IntExpr
{
    public readonly record struct Result(long? Value, string? Error);

    /// <param name="lookup">이름 → 값. null 이면 그 상수는 값이 없다(앞에서 이미 오류) -- 그때는 오류 없이 값도 없이 끝낸다.</param>
    public static Result Evaluate(string expr, Func<string, long?> lookup, TypeInfo type)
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

    private sealed class Parser(string text, Func<string, long?> lookup, TypeInfo type)
    {
        private int _pos;

        public long ParseAll()
        {
            var value = ParseSum();
            SkipSpace();
            if (_pos < text.Length)
            {
                throw new FormatException($"정수 식을 계산할 수 없다({text}, {_pos + 1}번째 글자 '{text[_pos]}')");
            }

            return value;
        }

        private long ParseSum()
        {
            var value = ParseProduct();
            while (true)
            {
                SkipSpace();
                if (Eat('+'))
                {
                    value = Check(Apply(value, ParseProduct(), (a, b) => checked(a + b)));
                }
                else if (Eat('-'))
                {
                    value = Check(Apply(value, ParseProduct(), (a, b) => checked(a - b)));
                }
                else
                {
                    return value;
                }
            }
        }

        private long ParseProduct()
        {
            var value = ParseUnary();
            while (true)
            {
                SkipSpace();
                if (Eat('*'))
                {
                    value = Check(Apply(value, ParseUnary(), (a, b) => checked(a * b)));
                }
                else if (Peek('/') || Peek('%'))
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

        private long ParseUnary()
        {
            SkipSpace();
            return Eat('-') ? Check(Apply(0, ParseUnary(), (a, b) => checked(a - b))) : ParsePrimary();
        }

        private long ParsePrimary()
        {
            SkipSpace();
            if (Eat('('))
            {
                var value = ParseSum();
                SkipSpace();
                if (!Eat(')'))
                {
                    throw new FormatException($"정수 식의 괄호가 닫히지 않았다({text})");
                }

                return value;
            }

            if (Eat('{'))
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

                if (_pos > hexStart && long.TryParse(text[hexStart.._pos], NumberStyles.AllowHexSpecifier, CultureInfo.InvariantCulture, out var hex)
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

                if (_pos > start && long.TryParse(text[start.._pos], NumberStyles.None, CultureInfo.InvariantCulture, out var number)
                    && !IsIdentChar())
                {
                    return Check(number);
                }
            }

            throw new FormatException($"정수 식을 계산할 수 없다({text}, {start + 1}번째 글자부터) -- 정수·{{이름}}·+ - * / % ( ) 만 쓴다");
        }

        // 숫자 바로 뒤 글자(접미사 u·L·f, 소수점)는 받지 않는다 -- 두 언어 뜻이 다를 수 있다.
        private bool IsIdentChar() => _pos < text.Length && (char.IsAsciiLetterOrDigit(text[_pos]) || text[_pos] is '_' or '.');

        private long Apply(long a, long b, Func<long, long, long> op)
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

        private long Check(long value) => value < type.Min || value > type.Max
            ? throw new FormatException($"식의 값 {value} 이 {type.Name} 범위({type.Min} ~ {type.Max}) 밖이다(중간 계산 포함 -- C++ 과 C# 값이 갈린다, {text})")
            : value;

        private void SkipSpace()
        {
            while (_pos < text.Length && text[_pos] == ' ')
            {
                _pos++;
            }
        }

        private bool Peek(char c) => _pos < text.Length && text[_pos] == c;

        private bool Eat(char c)
        {
            if (!Peek(c))
            {
                return false;
            }

            _pos++;
            return true;
        }
    }
}
