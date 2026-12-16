using Godot;

namespace GameClient.Game.Fx;

/// <summary>모델에서 긴 쪽(날아가는 쪽에 맞출 축). polyfork 소품은 모델마다 다르다.</summary>
public enum LongAxis
{
    // 칼·도끼(손잡이가 바닥 쪽)
    Y,
    // 창
    X,
    // 화살
    Z,
}

/// <summary>
/// 날아가는 모습만. 맞았는지는 판정(샌드박스 SandboxJudge, 게임은 서버)이 정하고, 여기는 정해진 거리까지 날아간 뒤 사라진다.
/// 전투 샌드박스와 게임 화면이 같이 쓴다.
/// </summary>
public sealed partial class FlyingProjectile : Node3D
{
    // 라디안
    private const float SpinPerSecond = 18f;
    // 실제 크기(칼 0.37m)는 쿼터뷰에서 안 보여 보이는 것만 키운다(판정과 무관)
    private const float DrawScale = 1.6f;
    private const Int32 QuarterTurnDegrees = 90;

    private readonly Node3D _spinner;
    private readonly Vector3 _direction;
    private readonly float _speed;
    private readonly float _distance;
    private readonly bool _isSpinning;
    private readonly Action<Vector3>? _onArrive;
    private float _traveled;

    /// <param name="model">CreateProp 결과(바닥 가운데가 원점). 긴 쪽이 날아가는 쪽(+X)을 보게 돌린다.</param>
    public FlyingProjectile(Node3D model, LongAxis axis, Vector3 direction, float speed, float distance,
        bool isSpinning, Action<Vector3>? onArrive)
    {
        _direction = direction;
        _speed = speed;
        _distance = distance;
        _isSpinning = isSpinning;
        _onArrive = onArrive;
        Rotation = new Vector3(0, SpellVfx.FacingOf(direction), 0);
        _spinner = new Node3D { Scale = Vector3.One * DrawScale };
        AddChild(_spinner);
        // Y 로 긴 모델은 Z 축으로 -90도(끝이 +X), Z 로 긴 모델은 Y 축으로 90도(+Z 가 +X 로) 돌린다.
        model.RotationDegrees = axis switch
        {
            LongAxis.Y => new Vector3(0, 0, -QuarterTurnDegrees),
            LongAxis.Z => new Vector3(0, QuarterTurnDegrees, 0),
            _ => Vector3.Zero,
        };
        _spinner.AddChild(model);
    }

    public override void _Process(double delta)
    {
        var step = Math.Min(_speed * (float)delta, _distance - _traveled);
        _traveled += step;
        Position += _direction * step;
        if (_isSpinning)
        {
            _spinner.Rotation = new Vector3(0, 0, _spinner.Rotation.Z - (SpinPerSecond * (float)delta));
        }

        if (_traveled >= _distance)
        {
            _onArrive?.Invoke(GlobalPosition);
            QueueFree();
        }
    }
}
