// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/bot.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
namespace GameClient.Net;

/// <summary>
/// 그 접속을 누가 조종하나. World 가 로그인 때 정하고(클라이언트가 스스로 정할 수 없다) W2ZEnterZone 으로 존에 넘긴다.
/// 존은 None 이 아닌 접속의 상태 알림(C2ZBotState)만 받는다.
/// </summary>
public enum BotKind : byte
{
    /// <summary>사람이 조종한다</summary>
    None = 0,
    /// <summary>오프라인 모드. 유저가 접속을 끊은 뒤 BotServer 가 일회용 토큰으로 들어와 대신 조종한다(머리 위 "[오프라인]")</summary>
    Offline = 1,
    /// <summary>개발 봇. BotServer 설정(bot.cfg dev_bots.*)의 계정으로 일반 로그인한 봇(머리 위 "[봇]")</summary>
    Dev = 2,
}

/// <summary>
/// 봇이 지금 하는 일 = 봇 행동 트리(BotServer BotBrain)의 맨 위 가지 하나. 값 순서가 트리의 우선순위다(작은 값을 먼저 검사한다) --
/// 클라이언트 봇 패널이 이 순서대로 세로 목록을 그리고 지금 가지에 불을 켠다. 가지를 늘리거나 순서를 바꾸면 트리와 같이 고친다.
/// 머리 위 이름표 옆에도 보인다. 봇이 바뀔 때만 알린다(C2ZBotState).
/// </summary>
public enum BotState : byte
{
    /// <summary>봇이 아니거나 아직 알리지 않았다</summary>
    None = 0,
    /// <summary>쓰러졌다. 서버의 자동 부활을 기다린다</summary>
    Dead = 1,
    /// <summary>HP 가 낮아 멈춰 쉬는 중</summary>
    Resting = 2,
    /// <summary>가까운 룻을 주우러 가는 중</summary>
    Looting = 3,
    /// <summary>가까운 몬스터와 싸우는 중</summary>
    Hunting = 4,
    /// <summary>경로 다음 지점으로 이동 중</summary>
    Moving = 5,
}
