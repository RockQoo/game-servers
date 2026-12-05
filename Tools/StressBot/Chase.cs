namespace StressBot;

/// <summary>
/// 봇이 목표(몬스터·룻·돌아다닐 곳)로 다가가는 한 걸음. 소켓·상태 없이 값만 다루는 순수 함수라 따로 확인할 수 있다.
/// </summary>
public static class Chase
{
    /// <summary>
    /// 몬스터를 쫓을 때 멈추는 거리: 사거리보다 조금(1.5) 안쪽, 0 아래로는 내려가지 않는다. csv 는 사거리 0.5 부터 받으므로
    /// 그대로 빼면 음수가 되어 목표를 지나쳤다 돌아오기를 되풀이하고 사거리에 들지 못했다(리뷰 R1).
    /// </summary>
    public static float StopDistance(float attackRange) => MathF.Max(0f, attackRange - 1.5f);

    /// <summary>
    /// (x, y)에서 목표 쪽으로 최대 maxStep 만큼, 목표와 stopAt 거리가 되면 멈춘다. 움직이지 않으면 null.
    /// 목표와 같은 자리(거리 0)면 방향이 없으므로 움직이지 않는다(정규화하면 0/0 = NaN).
    /// </summary>
    public static (float X, float Y)? Step(float x, float y, float goalX, float goalY, float stopAt, float maxStep)
    {
        var dx = goalX - x;
        var dy = goalY - y;
        var distance = MathF.Sqrt((dx * dx) + (dy * dy));
        if (distance <= 0f || distance <= stopAt)
        {
            return null;
        }

        var step = MathF.Min(maxStep, distance - stopAt);
        return (x + (dx / distance * step), y + (dy / distance * step));
    }
}
