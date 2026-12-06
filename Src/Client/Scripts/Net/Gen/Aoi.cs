// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/aoi.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
namespace GameClient.Net;

public static partial class ZoneLayout
{
    /// <summary>
    /// 시야(AOI) 격자 한 칸(월드 단위, Zone AoiGrid::kCellSize). 원거리 사거리(20)보다 크다 -- 때릴 수 있는 대상은 언제나
    /// 둘레 3x3(Near) 안에 있다. 존 한 변(zones.csv size)은 이 배수여야 시야 칸이 존 경계에서 잘리지 않는다.
    /// </summary>
    public const float AoiCellSize = 25.0f;
}
