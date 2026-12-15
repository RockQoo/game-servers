namespace GameClient.Net;

/// <summary>
/// 내 HP 통지(Z2CHpNotify)는 둘레 묶음으로 와서, 옛 존 것이 다른 서버 연결로 새 존 입장 HP 보다 늦게 닿을 수 있다.
/// 그래서 마지막 입장 통지의 존이 보낸 것만 받는다. 클라이언트와 StressBot 이 같은 판단을 쓴다(BotServer 는 C++ BotAgent).
/// </summary>
public static class OwnHpFilter
{
    public static bool ShouldAccept(UInt32 notifyZoneId, UInt32 enteredZoneId) => notifyZoneId == enteredZoneId;
}
