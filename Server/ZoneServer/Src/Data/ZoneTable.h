#pragma once

#include "App/ZoneDef.h"

#include "Server/Common/Src/Ids.h"

namespace Core
{
    class CsvFile;
}

class GameData;

// 존 배치 테이블 Data/zones.csv. 서버와 클라이언트(ZoneLayout)가 **같은 파일**을 읽는다.
//
//   id, column, row, size  -- 격자 칸과 한 변 길이(행 0 이 위쪽 = y 가 큰 쪽)
//
// Load     : 줄마다 형식·범위, 같은 표 안의 겹침(id, 같은 칸에 두 존, 존마다 다른 한 변, 시야 칸의 배수가 아닌 한 변)
// PostLoad : 격자 크기를 알아야 하는 것 -- 빈 칸 검사, 존마다 좌표 범위(ZoneDef) 계산
//
// 서버가 안 쓰는 열(key·name)은 읽지 않는다.
class ZoneTable final
{
public:
    void Load(const Core::CsvFile& file);
    void PostLoad(const GameData& data);

    // 그 존의 좌표 범위. 채널은 기본값(1)이라 담당 프로세스가 덮어쓴다. 없는 존이면 nullptr.
    [[nodiscard]] const ZoneDef* Find(const Common::ZoneId zoneId) const noexcept;
    [[nodiscard]] std::span<const ZoneDef> All() const noexcept { return _zones; }

private:
    struct Row
    {
        Common::ZoneId zoneId{};
        int64_t column{};
        int64_t row{};
        float size{};
    };

    std::string _fileName;
    std::vector<Row> _rows;        // Load 가 채운다
    std::vector<ZoneDef> _zones;   // PostLoad 가 만든다. id 순서
};
