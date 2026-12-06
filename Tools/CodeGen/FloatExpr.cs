namespace CodeGen;

/// <summary>
/// float 상수 식(expr)의 모양만 본다(2차 리뷰 C1-06). 식은 그대로 두 언어에 나가므로 둘에 똑같이 맞는 것만 받는다:
/// {이름}(float 상수인지는 <see cref="Validator"/>가 본다), <c>1.5f</c> 꼴 숫자(숫자.숫자f), + - * / ( ), 단항 -.
/// f 없는 소수(<c>0.05</c>)는 C# 에서 double 이라 float 상수에 못 넣고(CS0266), 정수(<c>2</c>)는 정수 연산(<c>1 / 2</c> = 0)이 섞이고,
/// <c>5.f</c>·<c>.5f</c>·<c>%</c>·<c>//</c>·함수 호출은 한쪽 언어에서만 맞거나 뜻이 다르다. 피연산자가 모두 float 이면 두 언어 모두
/// IEEE float 연산이라 값이 같다. 계산은 하지 않는다.
/// </summary>
public static class FloatExpr
{
    /// <returns>틀리면 오류 문구, 맞으면 null.</returns>
    public static string? Check(string expr)
    {
        try
        {
            new Parser(expr).ParseAll();
            return null;
        }
        catch (FormatException e)
        {
            return e.Message;
        }
    }

    private sealed class Parser(string text)
    {
        private int _pos;

        public void ParseAll()
        {
            ParseSum();
            SkipSpace();
            if (_pos < text.Length)
            {
                throw Unreadable();
            }
        }

        private void ParseSum()
        {
            ParseProduct();
            while (Eat('+') || Eat('-'))
            {
                ParseProduct();
            }
        }

        private void ParseProduct()
        {
            ParseUnary();
            while (Eat('*') || Eat('/'))
            {
                ParseUnary();
            }
        }

        private void ParseUnary()
        {
            if (Eat('-'))
            {
                ParseUnary();
                return;
            }

            ParsePrimary();
        }

        private void ParsePrimary()
        {
            SkipSpace();
            if (Eat('('))
            {
                ParseSum();
                if (!Eat(')'))
                {
                    throw new FormatException($"float 식의 괄호가 닫히지 않았다({text})");
                }

                return;
            }

            if (Eat('{'))
            {
                var end = text.IndexOf('}', _pos);
                if (end < 0)
                {
                    throw new FormatException($"float 식의 {{ 가 닫히지 않았다({text})");
                }

                _pos = end + 1;
                return;
            }

            if (_pos < text.Length && (char.IsAsciiDigit(text[_pos]) || text[_pos] == '.'))
            {
                var start = _pos;
                while (_pos < text.Length && (char.IsAsciiLetterOrDigit(text[_pos]) || text[_pos] is '.' or '_'))
                {
                    _pos++;
                }

                var number = text[start.._pos];
                if (!System.Text.RegularExpressions.Regex.IsMatch(number, @"^[0-9]+\.[0-9]+f$"))
                {
                    throw new FormatException($"float 식의 숫자 {number} 는 1.5f 처럼 소수점과 f 를 붙인다({text})");
                }

                return;
            }

            throw Unreadable();
        }

        private FormatException Unreadable() => new(_pos < text.Length
            ? $"float 식을 읽을 수 없다({text}, {_pos + 1}번째 글자 '{text[_pos]}') -- {{이름}}·1.5f·+ - * / ( ) 만 쓴다"
            : $"float 식을 읽을 수 없다({text}, 식이 중간에 끝났다) -- {{이름}}·1.5f·+ - * / ( ) 만 쓴다");

        private void SkipSpace()
        {
            while (_pos < text.Length && text[_pos] == ' ')
            {
                _pos++;
            }
        }

        private bool Eat(char c)
        {
            SkipSpace();
            if (_pos >= text.Length || text[_pos] != c)
            {
                return false;
            }

            _pos++;
            return true;
        }
    }
}
