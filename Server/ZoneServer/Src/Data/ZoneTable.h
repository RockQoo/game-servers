#pragma once

#include "App/ZoneDef.h"

#include "Server/Common/Src/Ids.h"

namespace Core
{
    class CsvFile;
}

// 존 배치 테이블 Data/zones.csv. 서버와 클라이언트(ZoneLayout)가 **같은 파일**을 읽는다.
//
//   id, column, row, size  -- 격자 칸과 한 변 길이. 좌표 범위(ZoneDef)는 여기서 계산한다(행 0 이 위쪽 = y 가 큰 쪽)
//
// 서버가 안 쓰는 열(key·name)은 읽지 않는다. 틀린 표는 던진다: id 겹침, 같은 칸에 두 존, 존마다 다른 한 변,
// 시야 칸(AoiGrid::kCellSize)의 배수가 아닌 한 변, 격자의 빈 칸, 존이 하나도 없음.
class ZoneTable final
{
public:
    [[nodiscard]] static ZoneTable Load(const std::string& path);
    [[nodiscard]] static ZoneTable Parse(const std::string_view csv);
    [[nodiscard]] static ZoneTable Build(const Core::CsvFile& file);

    // 그 존의 좌표 범위. 채널은 기본값(1)이라 담당 프로세스가 덮어쓴다. 없는 존이면 nullptr.
    [[nodiscard]] const ZoneDef* Find(const Common::ZoneId zoneId) const noexcept;
    [[nodiscard]] std::span<const ZoneDef> Zones() const noexcept { return _zones; }

private:
    ZoneTable() = default;

    std::vector<ZoneDef> _zones;   // id 순서
};
