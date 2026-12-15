#pragma once

namespace Core
{
    // 첫 줄이 열 이름인 CSV 표(# 줄 주석, 맨 앞 BOM 은 엑셀이 붙여 뗀다). 열은 이름으로 찾고
    // 모르는 열은 무시한다: 서버와 클라이언트가 같은 파일을 읽고 클라이언트만 쓰는 열이 섞여 있다.
    // 틀린 데이터는 파일 이름·줄 번호와 함께 던진다(기동이 멈췄을 때 고칠 곳이 바로 보이게).
    class CsvFile
    {
    public:
        class Row
        {
        public:
            [[nodiscard]] std::string_view Text(const std::string_view column) const;
            [[nodiscard]] int64_t Int(const std::string_view column, const int64_t minValue,
                                      const int64_t maxValue) const;
            [[nodiscard]] float Float(const std::string_view column, const float minValue, const float maxValue) const;

            // 1부터, 열 이름 줄이 1.
            [[nodiscard]] size_t Line() const noexcept { return _line; }

            // "monsters.csv:3 hp" 처럼 오류 메시지 앞에 붙일 위치.
            [[nodiscard]] std::string Where(const std::string_view column) const;

        private:
            friend class CsvFile;
            Row(const CsvFile& file, std::vector<std::string> cells, const size_t line)
                : _file(&file), _cells(std::move(cells)), _line(line)
            {
            }

            const CsvFile* _file;
            std::vector<std::string> _cells;
            size_t _line;
        };

        [[nodiscard]] static CsvFile Load(const std::string& path);

        // 파일 없이 문자열에서 읽는다(테스트). name 은 오류 메시지에 들어간다.
        [[nodiscard]] static CsvFile Parse(const std::string_view text, std::string name);

        // 행이 표(this)를 가리키므로 옮기면 가리키는 곳을 다시 잡는다.
        CsvFile(CsvFile&& other) noexcept;
        CsvFile& operator=(CsvFile&& other) noexcept;
        CsvFile(const CsvFile&) = delete;
        CsvFile& operator=(const CsvFile&) = delete;
        ~CsvFile() = default;

        [[nodiscard]] const std::string& Name() const noexcept { return _name; }
        [[nodiscard]] bool HasColumn(const std::string_view column) const;
        [[nodiscard]] std::span<const Row> Rows() const noexcept { return _rows; }

    private:
        explicit CsvFile(std::string name) : _name(std::move(name)) {}

        [[nodiscard]] size_t ColumnIndex(const std::string_view column, const size_t line) const;
        void Rebind() noexcept;

        std::string _name;
        std::vector<std::string> _columns;
        std::vector<Row> _rows;
    };
}
