#include "pch.h"
#include "Server/Core/Src/Base/CsvFile.h"

#include "Server/Core/Src/Base/CoreException.h"

namespace Core
{
    namespace
    {
        [[nodiscard]] std::string_view Trim(std::string_view text) noexcept
        {
            const auto isSpace = [](const char c) { return c == ' ' || c == '\t' || c == '\r'; };
            while (!text.empty() && isSpace(text.front())) { text.remove_prefix(1); }
            while (!text.empty() && isSpace(text.back())) { text.remove_suffix(1); }
            return text;
        }

        // 한 줄을 칸으로 나눈다. 따옴표 안의 쉼표는 칸을 나누지 않고, "" 는 " 하나다.
        // 따옴표 밖의 앞뒤 공백은 지운다(손으로 맞춘 "id, name" 도 읽히게).
        [[nodiscard]] std::vector<std::string> SplitLine(const std::string_view line, const std::string& name,
                                                         const size_t lineNumber)
        {
            std::vector<std::string> cells;
            std::string cell;
            bool isQuoted = false;
            bool isCellQuoted = false;
            for (size_t i = 0; i < line.size(); ++i)
            {
                const char c = line[i];
                if (isQuoted)
                {
                    if (c == '"' && i + 1 < line.size() && line[i + 1] == '"')
                    {
                        cell.push_back('"');
                        ++i;
                    }
                    else if (c == '"')
                    {
                        isQuoted = false;
                    }
                    else
                    {
                        cell.push_back(c);
                    }
                }
                else if (c == '"' && Trim(cell).empty())
                {
                    cell.clear();
                    isQuoted = true;
                    isCellQuoted = true;
                }
                else if (c == ',')
                {
                    cells.emplace_back(isCellQuoted ? cell : std::string(Trim(cell)));
                    cell.clear();
                    isCellQuoted = false;
                }
                else if (!isCellQuoted)
                {
                    cell.push_back(c);
                }
                else if (c != ' ' && c != '\t' && c != '\r')
                {
                    throw CoreException(ECoreErrorCode::InvalidArgument,
                                        std::format("{}:{} 닫는 따옴표 뒤에 글자가 있다", name, lineNumber));
                }
            }

            if (isQuoted)
            {
                throw CoreException(ECoreErrorCode::InvalidArgument,
                                    std::format("{}:{} 따옴표가 닫히지 않았다", name, lineNumber));
            }
            cells.emplace_back(isCellQuoted ? cell : std::string(Trim(cell)));
            return cells;
        }
    }

    CsvFile CsvFile::Load(const std::string& path)
    {
        std::ifstream file(path, std::ios::binary);
        if (!file.is_open())
        {
            throw CoreException(ECoreErrorCode::InvalidArgument, std::format("데이터 파일이 없다: {}", path));
        }

        const std::string text{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
        return Parse(text, std::filesystem::path(path).filename().string());
    }

    CsvFile CsvFile::Parse(std::string_view text, std::string name)
    {
        CsvFile csv(std::move(name));

        constexpr std::string_view kBom = "\xEF\xBB\xBF";
        if (text.starts_with(kBom))
        {
            text.remove_prefix(kBom.size());
        }

        size_t lineNumber = 0;
        for (const auto rawLine : std::views::split(text, '\n'))
        {
            ++lineNumber;
            const auto line = Trim(std::string_view(rawLine.begin(), rawLine.end()));
            if (line.empty() || line.front() == '#')
            {
                continue;
            }

            auto cells = SplitLine(line, csv._name, lineNumber);
            if (csv._columns.empty())
            {
                for (const auto& column : cells)
                {
                    if (column.empty() || std::ranges::count(cells, column) > 1)
                    {
                        throw CoreException(ECoreErrorCode::InvalidArgument,
                                            std::format("{}:{} 열 이름이 비었거나 겹친다: '{}'", csv._name, lineNumber, column));
                    }
                }
                csv._columns = std::move(cells);
                continue;
            }

            if (cells.size() != csv._columns.size())
            {
                throw CoreException(ECoreErrorCode::InvalidArgument,
                                    std::format("{}:{} 칸이 {}개다(열은 {}개)", csv._name, lineNumber, cells.size(),
                                                csv._columns.size()));
            }
            csv._rows.push_back(Row(csv, std::move(cells), lineNumber));
        }

        if (csv._columns.empty())
        {
            throw CoreException(ECoreErrorCode::InvalidArgument, std::format("{}: 열 이름 줄이 없다", csv._name));
        }
        return csv;
    }

    CsvFile::CsvFile(CsvFile&& other) noexcept
        : _name(std::move(other._name))
        , _columns(std::move(other._columns))
        , _rows(std::move(other._rows))
    {
        Rebind();
    }

    CsvFile& CsvFile::operator=(CsvFile&& other) noexcept
    {
        _name = std::move(other._name);
        _columns = std::move(other._columns);
        _rows = std::move(other._rows);
        Rebind();
        return *this;
    }

    void CsvFile::Rebind() noexcept
    {
        for (auto& row : _rows)
        {
            row._file = this;
        }
    }

    bool CsvFile::HasColumn(const std::string_view column) const
    {
        return std::ranges::find(_columns, column) != _columns.end();
    }

    size_t CsvFile::ColumnIndex(const std::string_view column, const size_t line) const
    {
        const auto found = std::ranges::find(_columns, column);
        if (found == _columns.end())
        {
            throw CoreException(ECoreErrorCode::InvalidArgument,
                                std::format("{}:{} '{}' 열이 없다", _name, line, column));
        }
        return static_cast<size_t>(found - _columns.begin());
    }

    std::string CsvFile::Row::Where(const std::string_view column) const
    {
        return std::format("{}:{} {}", _file->_name, _line, column);
    }

    std::string_view CsvFile::Row::Text(const std::string_view column) const
    {
        return _cells[_file->ColumnIndex(column, _line)];
    }

    int64_t CsvFile::Row::Int(const std::string_view column, const int64_t minValue, const int64_t maxValue) const
    {
        const auto text = Text(column);
        int64_t value = 0;
        const auto [end, errc] = std::from_chars(text.data(), text.data() + text.size(), value);
        if (text.empty() || errc != std::errc{} || end != text.data() + text.size())
        {
            throw CoreException(ECoreErrorCode::InvalidArgument,
                                std::format("{} 정수가 아니다: '{}'", Where(column), text));
        }
        if (value < minValue || value > maxValue)
        {
            throw CoreException(ECoreErrorCode::InvalidArgument,
                                std::format("{} {} 은 {}~{} 밖이다", Where(column), value, minValue, maxValue));
        }
        return value;
    }

    float CsvFile::Row::Float(const std::string_view column, const float minValue, const float maxValue) const
    {
        const auto text = Text(column);
        float value = 0;
        const auto [end, errc] = std::from_chars(text.data(), text.data() + text.size(), value);
        if (text.empty() || errc != std::errc{} || end != text.data() + text.size() || !std::isfinite(value))
        {
            throw CoreException(ECoreErrorCode::InvalidArgument,
                                std::format("{} 실수가 아니다: '{}'", Where(column), text));
        }
        if (value < minValue || value > maxValue)
        {
            throw CoreException(ECoreErrorCode::InvalidArgument,
                                std::format("{} {} 은 {}~{} 밖이다", Where(column), value, minValue, maxValue));
        }
        return value;
    }
}
