using Godot;

namespace GameClient.Game;

/// <summary>
/// 기술의 시전자 이동(돌진·점멸). 서버는 요청 순간 옮겼지만 화면은 동작에 맞춰 skills.csv move_from_ms 에 시작해 move_to_ms 에 끝낸다.
/// </summary>
public partial class CharacterView
{
    // 기다리는 남은 초(음수 = 없음)
    private double _dashWait = -1;
    private Vector3 _dashTo;
    private float _dashSeconds;
    private bool _isDashBlink;
    private Action? _onDashStart;

    /// <summary>delay 초 기다렸다가 돌진은 seconds 동안 미끄러지고, 점멸은 회피 점멸처럼 바로 옮긴다(onStart 는 그 순간).</summary>
    public void DashTo(Vector3 to, double delay, float seconds, bool isBlink, Action? onStart = null)
    {
        _dashTo = to;
        _dashSeconds = seconds;
        _isDashBlink = isBlink;
        _onDashStart = onStart;
        _dashWait = Math.Max(0, delay);
        if (_dashWait <= 0)
        {
            StartDash();
        }
    }

    private void TickPendingDash(float dt)
    {
        if (_dashWait < 0)
        {
            return;
        }

        _dashWait -= dt;
        if (_dashWait <= 0)
        {
            StartDash();
        }
    }

    private void StartDash()
    {
        _dashWait = -1;
        _onDashStart?.Invoke();
        _onDashStart = null;
        if (_isDashBlink)
        {
            Dodge(_dashTo, true);
            return;
        }

        SlideTo(_dashTo, Mathf.Max(_dashSeconds, KnockSeconds));
    }
}
