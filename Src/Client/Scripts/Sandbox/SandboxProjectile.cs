using Godot;

namespace GameClient.Sandbox;

/// <summary>날아가는 모습만. 맞았는지는 <see cref="SandboxJudge"/>가 정하고, 여기는 정해진 거리까지 날아간 뒤 사라진다.</summary>
public sealed partial class SandboxProjectile : Node3D
{
    // 라디안
    private const float SpinPerSecond = 18f;
    // 실제 크기(칼 0.37m)는 쿼터뷰에서 안 보여 보이는 것만 키운다(판정과 무관)
    private const float DrawScale = 1.6f;
    // 칼·도끼(Y 로 긴 모델)를 눕히는 각도
    private const Int32 LayDownDegrees = 90;

    private readonly Node3D _spinner;
    private readonly Vector3 _direction;
    private readonly float _speed;
    private readonly float _distance;
    private readonly bool _isSpinning;
    private readonly Action<Vector3>? _onArrive;
    private float _traveled;

    /// <param name="model">CreateProp 결과(바닥 가운데가 원점). 긴 쪽이 날아가는 쪽(+X)을 보게 돌린다.</param>
    public SandboxProjectile(Node3D model, bool isLongAxisX, Vector3 direction, float speed, float distance,
        bool isSpinning,
        Action<Vector3>? onArrive)
    {
        _direction = direction;
        _speed = speed;
        _distance = distance;
        _isSpinning = isSpinning;
        _onArrive = onArrive;
        Rotation = new Vector3(0, SandboxActor.FacingOf(direction), 0);
        _spinner = new Node3D { Scale = Vector3.One * DrawScale };
        AddChild(_spinner);
        // 칼·도끼는 Y 로 길다(손잡이가 바닥 쪽): Z 축으로 -90도 돌려 끝이 앞(+X)을 보게. 창은 이미 X 로 길다.
        if (!isLongAxisX)
        {
            model.RotationDegrees = new Vector3(0, 0, -LayDownDegrees);
        }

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
