#include "pch.h"
#include "Server/Core/Src/Base/ConfigFile.h"

#include "Server/Core/Src/Base/CoreException.h"
#include "Server/Core/Src/Log/LogProxy.h"

namespace Core
{
    namespace
    {
        constexpr std::string_view kUtf8Bom = "\xEF\xBB\xBF";

        [[nodiscard]] std::string_view Trim(std::string_view text) noexcept
        {
            const auto isSpace = [](const char c) { return c == ' ' || c == '\t' || c == '\r'; };
            while (!text.empty() && isSpace(text.front())) { text.remove_prefix(1); }
            while (!text.empty() && isSpace(text.back())) { text.remove_suffix(1); }
            return text;
        }

        // 공백 뒤의 # 만 주석으로 본다: 값 자체에 # 이 들어갈 수 있게.
        [[nodiscard]] std::string_view StripInlineComment(const std::string_view value) noexcept
        {
            for (size_t i = 1; i < value.size(); ++i)
            {
                if (value[i] == '#' && (value[i - 1] == ' ' || value[i - 1] == '\t'))
                {
                    return Trim(value.substr(0, i));
                }
            }
            return value;
        }
    }

    ConfigFile ConfigFile::Load(const std::string& path)
    {
        ConfigFile config;
        config._path = path;

        std::ifstream file(path);
        if (!file.is_open())
        {
            return config;
        }

        config._isLoaded = true;

        std::string line;
        size_t lineNo = 0;
        while (std::getline(file, line))
        {
            ++lineNo;

            // cfg 는 아무 편집기로나 열어 BOM 이 붙어 온다. 안 떼면 멀쩡해 보이는 첫 줄 주석이
            // "1번 줄에 '=' 가 없다"로 기동을 멈춘다.
            if (lineNo == 1 && line.starts_with(kUtf8Bom))
            {
                line.erase(0, kUtf8Bom.size());
            }

            const auto trimmed = Trim(line);
            if (trimmed.empty() || trimmed.front() == '#')
            {
                continue;
            }

            const auto separator = trimmed.find('=');
            if (separator == std::string_view::npos)
            {
                throw CoreException(ECoreErrorCode::InvalidArgument,
                                     path + "(" + std::to_string(lineNo) + "): '=' 가 없는 줄");
            }

            const auto key = Trim(trimmed.substr(0, separator));
            const auto value = StripInlineComment(Trim(trimmed.substr(separator + 1)));
            if (key.empty())
            {
                throw CoreException(ECoreErrorCode::InvalidArgument,
                                     path + "(" + std::to_string(lineNo) + "): 키가 비어 있다");
            }

            config._values[std::string(key)] = std::string(value);
        }

        return config;
    }

    const std::string* ConfigFile::Find(const std::string_view key) const
    {
        const auto it = _values.find(std::string(key));
        if (it == _values.end())
        {
            return nullptr;
        }

        _usedKeys.insert(it->first);
        return &it->second;
    }

    std::string ConfigFile::GetString(const std::string_view key, const std::string_view fallback) const
    {
        const auto* value = Find(key);
        return value != nullptr ? *value : std::string(fallback);
    }

    int64_t ConfigFile::GetInt64(const std::string_view key, const int64_t fallback,
                                  const int64_t minValue, const int64_t maxValue) const
    {
        const auto* text = Find(key);
        if (text == nullptr)
        {
            return fallback;
        }

        int64_t parsed{};
        const auto* begin = text->data();
        const auto* end = begin + text->size();
        const auto result = std::from_chars(begin, end, parsed);

        // from_chars 는 앞부분만 읽고 성공한다: ptr 이 끝까지 갔는지 봐야 `8 threads` 가 통과하지 않는다.
        if (result.ec != std::errc{} || result.ptr != end)
        {
            throw CoreException(ECoreErrorCode::InvalidArgument,
                                 _path + ": '" + std::string(key) + "' 의 값이 정수가 아니다 (" + *text + ")");
        }

        if (parsed < minValue || parsed > maxValue)
        {
            throw CoreException(ECoreErrorCode::InvalidArgument,
                                 _path + ": '" + std::string(key) + "' 의 값이 범위를 벗어났다 (" + *text + ")");
        }

        return parsed;
    }

    double ConfigFile::GetDouble(const std::string_view key, const double fallback,
                                 const double minValue, const double maxValue) const
    {
        const auto* text = Find(key);
        if (text == nullptr)
        {
            return fallback;
        }

        double parsed{};
        const auto* begin = text->data();
        const auto* end = begin + text->size();
        const auto result = std::from_chars(begin, end, parsed);

        // from_chars 는 "nan"·"inf" 도 읽는다. NaN 은 아래 범위 비교를 모두 거짓으로 지나가므로 따로 막는다.
        if (result.ec != std::errc{} || result.ptr != end || !std::isfinite(parsed))
        {
            throw CoreException(ECoreErrorCode::InvalidArgument,
                                 _path + ": '" + std::string(key) + "' 의 값이 실수가 아니다 (" + *text + ")");
        }

        if (parsed < minValue || parsed > maxValue)
        {
            throw CoreException(ECoreErrorCode::InvalidArgument,
                                 _path + ": '" + std::string(key) + "' 의 값이 범위를 벗어났다 (" + *text + ")");
        }

        return parsed;
    }

    uint16_t ConfigFile::GetPort(const std::string_view key, const uint16_t fallback) const
    {
        // 0 은 "아무 포트나"가 되므로 받지 않는다.
        return static_cast<uint16_t>(GetInt64(key, fallback, 1, std::numeric_limits<uint16_t>::max()));
    }

    size_t ConfigFile::GetSize(const std::string_view key, const size_t fallback) const
    {
        return static_cast<size_t>(GetInt64(key, static_cast<int64_t>(fallback), 0,
                                             std::numeric_limits<int32_t>::max()));
    }

    std::chrono::milliseconds ConfigFile::GetMilliseconds(const std::string_view key,
                                                           const std::chrono::milliseconds fallback) const
    {
        return std::chrono::milliseconds(GetInt64(key, fallback.count(), 0,
                                                   std::numeric_limits<int32_t>::max()));
    }

    std::chrono::milliseconds ConfigFile::GetMillisecondsOrOff(const std::string_view key,
                                                                const std::chrono::milliseconds fallback,
                                                                const std::chrono::milliseconds minValue,
                                                                const std::chrono::milliseconds maxValue) const
    {
        // 범위는 파일에 적은 값만 본다(없는 키는 기본값 그대로).
        if (Find(key) == nullptr)
        {
            return fallback;
        }
        const auto value = std::chrono::milliseconds(GetInt64(key, fallback.count(), 0, maxValue.count()));
        if (value != std::chrono::milliseconds::zero() && value < minValue)
        {
            throw CoreException(ECoreErrorCode::InvalidArgument,
                                 std::format("{}: '{}' 의 값은 0(끔)이거나 {}~{} 이다 ({})", _path, key, minValue.count(),
                                             maxValue.count(), value.count()));
        }
        return value;
    }

    std::chrono::microseconds ConfigFile::GetMicroseconds(const std::string_view key,
                                                           const std::chrono::microseconds fallback) const
    {
        return std::chrono::microseconds(GetInt64(key, fallback.count(), 0,
                                                   std::numeric_limits<int32_t>::max()));
    }

    void ConfigFile::WarnUnusedKeys() const
    {
        for (const auto& [key, value] : _values)
        {
            if (_usedKeys.contains(key))
            {
                continue;
            }

            LOG.Warning(ELogCategory::General, "설정 파일에 아무도 읽지 않는 키가 있다(오타?)")
                .KV("Path", _path).KV("Key", key).KV("Value", value);
        }
    }
}
