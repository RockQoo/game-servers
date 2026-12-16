using Godot;

namespace GameClient.Game;

/// <summary>
/// 걷기·달리기 클립을 실제 이동 속도에 맞춰 튼다(속도 기준은 전투 샌드박스에서 맞춘 값), 기술마다 다른 공격 동작,
/// 이미 쓰러진 채 처음 보이는 유닛은 누운 자세로 시작.
/// </summary>
public partial class CharacterView
{
    private const string Run = "run";
    // 클립을 1배속으로 틀 때 발이 미끄러지지 않는 속도(m/s, 키 ReferenceHeight 모델). 샌드박스 WalkSpeed·RunSpeed 와 같다
    private const float WalkClipSpeed = 2.4f;
    private const float RunClipSpeed = 5.5f;
    // 이 속도(m/s)부터 달리기 클립(걷기·달리기 클립 속도 사이)
    private const float RunFromSpeed = 3.6f;
    // 키가 큰 모델은 보폭도 크다고 보고 기준 속도를 키 비율만큼 늘린다
    private const float ReferenceHeight = 1.7f;
    private const float MinClipScale = 0.5f;
    private const float MaxClipScale = 2f;
    // 위치가 띄엄띄엄 와도 클립이 프레임마다 바뀌지 않게 잰 속도를 부드럽게 따라간다
    private const float SpeedSmoothing = 8f;
    private const float MovingSpeed = 0.3f;

    private Vector3 _lastPosition;
    private bool _hasLastPosition;
    private float _speed;
    private bool _hasHp;
    private string _attackClip = Attack;
    private UInt64 _attackHitAtMs;
    // hit_ms 를 적지 않은 동작(몬스터 기본 공격 등)은 클립 길이의 이만큼 지나서 닿는다고 어림한다
    private const float GuessedHitFraction = 0.35f;
    private const float MaxGuessedHitSeconds = 0.45f;

    /// <summary>
    /// clips 는 skills.csv clip 열("a|b" 면 모델에 있는 첫 것), 비거나 모델에 없으면 기본 공격 동작.
    /// hitMs 는 동작을 시작하고 닿기까지(0 이면 클립 길이로 어림) -- <see cref="SecondsUntilAttackHit"/>가 쓴다.
    /// </summary>
    public void PlayAttack(string clips = "", Int32 hitMs = 0)
    {
        _attackClip = PickClip(clips);
        PlayOnce(_attackClip);
        if (_oneShot != _attackClip)
        {
            _attackHitAtMs = 0;
            return;
        }

        var seconds = hitMs > 0 ? hitMs / MsPerSecond : GuessHitSeconds(_attackClip);
        _attackHitAtMs = Time.GetTicksMsec() + (UInt64)(seconds * MsPerSecond);
    }

    /// <summary>지금 튼 공격 동작의 칼·손이 닿기까지 남은 초. 이미 닿았거나 동작이 없으면 0.</summary>
    public double SecondsUntilAttackHit()
    {
        var now = Time.GetTicksMsec();
        return _attackHitAtMs > now ? (_attackHitAtMs - now) / MsPerSecond : 0.0;
    }

    private float GuessHitSeconds(string clip) => _animator is null
        ? 0f
        : Math.Min((float)_animator.GetAnimation(clip).Length * GuessedHitFraction, MaxGuessedHitSeconds);

    private string PickClip(string clips)
    {
        foreach (var clip in clips.Split('|', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries))
        {
            if (_animator is not null && _animator.HasAnimation(clip))
            {
                return clip;
            }
        }

        return Attack;
    }

    private void MeasureSpeed(float dt)
    {
        if (dt <= 0f)
        {
            return;
        }

        var instant = _hasLastPosition ? (Position - _lastPosition).Length() / dt : 0f;
        _lastPosition = Position;
        _hasLastPosition = true;
        _speed = Mathf.Lerp(_speed, instant, Mathf.Clamp(dt * SpeedSmoothing, 0f, 1f));
    }

    // 순간 이동·넉백처럼 걷지 않고 옮긴 거리는 속도로 세지 않는다.
    private void ForgetLastPosition() => _hasLastPosition = false;

    private void PlayLocomotion()
    {
        if (_animator is null)
        {
            return;
        }

        if (_speed <= MovingSpeed)
        {
            _animator.SpeedScale = 1f;
            Play(Idle);
            return;
        }

        var heightRatio = _height / ReferenceHeight;
        var isRunning = _speed >= RunFromSpeed * heightRatio && _animator.HasAnimation(Run);
        var clipSpeed = (isRunning ? RunClipSpeed : WalkClipSpeed) * heightRatio;
        Play(isRunning ? Run : Walk);
        _animator.SpeedScale = Mathf.Clamp(_speed / clipSpeed, MinClipScale, MaxClipScale);
    }

    // 쓰러지는 동작을 처음부터 틀지 않고 마지막 장면(누운 자세)에 둔다.
    private void ShowDeadPose()
    {
        if (_animator is null || !_animator.HasAnimation(Die))
        {
            return;
        }

        _animator.SpeedScale = 1f;
        _animator.Play(Die);
        _animator.Seek(_animator.CurrentAnimationLength, true);
    }
}
