#pragma once

namespace Core
{
    // 첫 줄이 열 이름인 CSV 표(데이터 테이블: 몬스터 수치, 배치 등).
    //
    //   빈 줄, # 로 시작하는 줄은 건너뛴다(주석)
    //   "..." 로 감싼 칸은 쉼표를 담을 수 있고, 안의 "" 는 " 하나다
    //   맨 앞 UTF-8 BOM 은 떼어낸다(엑셀이 붙인다)
    //
    // **열은 이름으로 찾는다.** 열 순서를 바꾸거나 새 열을 끼워도 읽는 코드는 그대로다.
    // 모르는 열은 무시한다 -- 서버와 클라이언트가 같은 파일을 읽고, 클라이언트만 쓰는 열(이름, 모델)이 섞여 있다.
    //
    // **틀린 데이터는 던진다**(ConfigFile 과 같다). 없는 파일, 칸 수가 다른 줄, 없는 열, 숫자가 아니거나 범위 밖인 칸.
    // 메시지에 파일 이름과 줄 번호를 넣는다 -- 기동이 멈췄을 때 표의 어디를 고칠지 바로 보인다.
    class CsvFile
    {
    public:
        class Row
        {
        public:
            [[nodiscard]] std::string_view Text(const std::string_view column) const;
            [[nodiscard]] int64_t Int(const std::string_view column, const int64_t minValue, const int64_t maxValue) const;
            [[nodiscard]] float Float(const std::string_view column, const float minValue, const float maxValue) const;

            // 파일에서의 줄 번호(1부터, 열 이름 줄이 1). 호출부가 내용 오류를 알릴 때 쓴다.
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
