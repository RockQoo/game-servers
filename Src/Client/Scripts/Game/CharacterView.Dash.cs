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

    // 뒤에 온 넉백·회피가 이긴다(기다리던 돌진이 나중에 시작되면 그 최신 자리를 덮는다).
    private void CancelPendingDash()
    {
        _dashWait = -1;
        _onDashStart = null;
    }

    // 쓰러짐: 서버는 이미 도착 자리다. 쓰러진 몸이 나중에 미끄러지지 않게 기다리던 돌진을 버리고 바로 옮긴다.
    private void FinishPendingDashIfDead()
    {
        if (_isDead && _dashWait >= 0)
        {
            Place(_dashTo);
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
