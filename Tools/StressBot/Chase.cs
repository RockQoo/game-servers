namespace StressBot;

public static class Chase
{
    // 사거리보다 이만큼 안쪽에 선다
    private const float AttackRangeMargin = 1.5f;

    // 0 에서 자른다: csv 는 사거리 0.5 부터 받아 그대로 빼면 음수가 되고, 목표를 지나쳤다 돌아오기를 되풀이해 사거리에 들지 못한다.
    public static float StopDistance(float attackRange) => MathF.Max(0f, attackRange - AttackRangeMargin);

    // 움직이지 않으면 null. 거리 0 이면 움직이지 않는다: 정규화하면 0/0 = NaN.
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
