namespace StressBot;

/// <summary>
/// 봇 하나가 준비됐나(측정 구간을 열어도 되나). 걸어가는 시간이 측정에 섞이지 않게 gather·handoff 는 첫 목표 도착,
/// wander --home-zone 은 그 존 입장 통지까지 기다린다.
/// </summary>
public static class BotReadiness
{
    public static bool ShouldWaitForHomeZone(string mode, UInt32 homeZone) => mode == "wander" && homeZone != 0;

    public static bool ShouldWaitForArrival(string mode, UInt32 homeZone) =>
        mode is "gather" or "handoff" || ShouldWaitForHomeZone(mode, homeZone);

    // gather·handoff 의 도착은 원·첫 목표에 닿을 때다: 홈 존 입장으로 세우면 원에 닿기 전에 준비가 끝난다.
    // 전제: Bot 은 입장 통지에서 이 결과만으로 도착을 세운다(!_hasArrived 말고 조건을 더하지 않는다) -- 테스트는 Bot 을 보지 못한다.
    public static bool IsArrivalOnEnter(string mode, UInt32 homeZone, UInt32 enteredZone) =>
        ShouldWaitForHomeZone(mode, homeZone) && enteredZone == homeZone;

    public static bool IsReady(string mode, UInt32 homeZone, bool hasEntered, bool isIdle, bool hasArrived) =>
        hasEntered && (isIdle || !ShouldWaitForArrival(mode, homeZone) || hasArrived);
}
