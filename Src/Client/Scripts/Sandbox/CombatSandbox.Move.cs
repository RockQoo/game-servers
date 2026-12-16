using Godot;

namespace GameClient.Sandbox;

public sealed partial class CombatSandbox
{
    // ---- 이동·구르기 ----

    private static Vector3 DirectionOf(Key key) => key switch
    {
        Key.W => Vector3.Forward,
        Key.S => Vector3.Back,
        Key.A => Vector3.Left,
        _ => Vector3.Right,
    };

    private static Vector3 MoveInput()
    {
        var direction = Vector3.Zero;
        foreach (var key in new[] { Key.W, Key.A, Key.S, Key.D })
        {
            if (Input.IsKeyPressed(key))
            {
                direction += DirectionOf(key);
            }
        }

        return direction.LengthSquared() > 0 ? direction.Normalized() : Vector3.Zero;
    }

    private void UpdateMove(float dt)
    {
        var direction = MoveInput();
        if (direction == Vector3.Zero)
        {
            if (_now >= _settleUntil)
            {
                _player.Play(_kit.Idle, blend: StopBlendSeconds);
            }

            return;
        }

        _settleUntil = 0;

        var isRunning = Input.IsKeyPressed(Key.Shift);
        _player.Position += direction * (isRunning ? RunSpeed : WalkSpeed) * dt;
        _player.TurnTowards(direction, dt);
        _player.Play(isRunning ? "run" : "walk", blend: MoveBlendSeconds);
    }

    private void TryRoll(Vector3 direction)
    {
        if (_rollT >= 0 && _rollT < RollCancelAt)
        {
            return;
        }

        // 구르기는 기술을 끊는다(회피). 기술 쿨다운은 쓴 그대로 남고, 우클릭 연타는 처음부터.
        EndSkill();
        CancelSpell();
        _chainStep = -1;
        _buffered = -1;
        _rollDir = direction;
        _rollT = 0;
        _player.Facing = SandboxActor.FacingOf(direction);
        if (_kit.DodgeBlink is { } tint)
        {
            Blink(_player.Position + (direction * RollDistance), tint);
            _rollDistance = 0;
            _rollLength = DodgeBlinkSeconds;
            _player.Play("attack", blend: ActionBlendSeconds, shouldRestart: true);
            return;
        }

        _rollDistance = RollDistance;
        _rollLength = _player.ClipLength("roll") / RollAnimSpeed;
        _player.Play("roll", RollAnimSpeed, blend: ActionBlendSeconds, shouldRestart: true);
    }

    private void UpdateRoll(float dt)
    {
        var before = _rollT;
        _rollT += dt / _rollLength;
        var moved = RollProgress(_rollT) - RollProgress(before);
        _player.Position += _rollDir * _rollDistance * (float)moved;

        if (_rollT >= 1)
        {
            _rollT = -1;
        }
        else if (_rollT >= RollCancelAt && MoveInput() != Vector3.Zero)
        {
            _rollT = -1;
            UpdateMove(dt);
        }
    }

    // 처음에 빠르고 끝에 느리게(ease-out), RollMoveUntil 뒤로는 멈춘다.
    private static double RollProgress(double t)
    {
        var x = Math.Clamp(t / RollMoveUntil, 0, 1);
        return 1 - ((1 - x) * (1 - x));
    }
}
