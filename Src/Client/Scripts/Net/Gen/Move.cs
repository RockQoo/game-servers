// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/move.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
namespace GameClient.Net;

/// <summary>
/// 이동 거절 이유(서버 MoveValidator, Z2CMoveCorrect). 0 은 쓰지 않는다. 검사를 늘리면 값 하나와 MoveValidator::Validate 의 한 단락을 더한다.
/// Dead 말고는 서버가 그 사람의 누적 횟수에 센다(정상 플레이에서 나오지 않는 이유들이다). 보정 하나에 한 번 센다(보정이 닿기 전 날아오던 이동은 세지 않는다).
/// </summary>
public enum MoveReject : byte
{
    /// <summary>쓰러져 있다. 쓰러지는 순간 날아오던 이동이라 정상 플레이에서도 나온다(세지 않는다)</summary>
    Dead = 1,
    /// <summary>좌표가 NaN·무한이다</summary>
    NotFinite = 2,
    /// <summary>요청 하나가 zone.cfg move.max_step 보다 멀다(순간이동)</summary>
    TooFar = 3,
    /// <summary>이동 예산(직업 이동 속도 x 경과 시간 x move.speed_tolerance, 상한 move.budget_max_sec 초치)보다 멀다</summary>
    TooFast = 4,
    /// <summary>월드(zones.csv 격자 전체) 밖이다. 존 경계를 넘는 것은 존 이동이라 막지 않는다</summary>
    OutOfWorld = 5,

    // 예약(쓰지 않는 값, 재사용 금지): 0
}
