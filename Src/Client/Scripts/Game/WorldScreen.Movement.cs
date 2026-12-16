using GameClient.Net;
using GameClient.Ui;
using Godot;

namespace GameClient.Game;

// 내 이동: 손으로는 걷기가 기본이고 Shift 를 누르는 동안 달린다(직업 이동 속도). 자동 이동(확인용 인자·상점 가기·순회)은 달린다.
// 서버 이동 검사는 상한(직업 이동 속도)만 보므로 걷기는 그대로 받는다.
public partial class WorldScreen
{
    // 전투 샌드박스 걷기 2.4m/s(서버 좌표 1 = 0.25m). 달리기는 직업 이동 속도(classes.csv move_speed)
    private const float WalkSpeed = 9.6f;
    // 월드 밖 좌표는 맡는 존이 없어 서버가 이동을 처리할 곳을 못 찾는다.
    private const float WorldEdgeMargin = 0.01f;
    // 순회 점에 이만큼 들어오면 다음 점
    private const float TourPointReach = 2f;
    // 룻 바로 위에 서면 멈춰서 줍기 결과를 기다린다
    private const float LootStandDistance = 1f;

    private void MoveLocal(float dt)
    {
        dt = MoveCorrection.ClampStepSeconds(dt);
        // 쓰러진 동안은 서버도 이동을 받지 않는다. 구르는 중·밀린 직후·돌진 중은 서버가 정한 자리에서 다시 걷는다.
        if (_myHp <= 0 || Now < _dodgeLockUntil)
        {
            return;
        }

        var auto = AutoMoveDirection(dt);
        var direction = auto ?? ScreenToGround(KeyMoveInput());
        if (direction == Vector2.Zero)
        {
            return;
        }

        var isRunning = auto is not null || IsRunKeyHeld();
        var step = direction.Normalized() * (isRunning ? _myClass.MoveSpeed : WalkSpeed) * dt;
        _x = Math.Clamp(_x + step.X, WorldEdgeMargin, ZoneLayout.WorldMaxX - WorldEdgeMargin);
        _y = Math.Clamp(_y + step.Y, WorldEdgeMargin, ZoneLayout.WorldMaxY - WorldEdgeMargin);
        _isMoveDirty = true;
        _steppedAt = Now;
    }

    // null = 손 입력. 자동 이동이 멈춰 선 것이면 Vector2.Zero.
    private Vector2? AutoMoveDirection(float dt)
    {
        if (OfflineDemoDirection() is { } demo)
        {
            return demo;
        }

        if (ShopWalkDirection() is { } toShop)
        {
            return toShop;
        }

        if (_isTouring)
        {
            return TourDirection();
        }

        if (_main.Options.Goto is { } point && !_hasReachedGoto)
        {
            return GotoDirection(point, dt);
        }

        return FightApproachDirection();
    }

    private Vector2 TourDirection()
    {
        if (NearestLoot() is { } loot)
        {
            var toLoot = new Vector2(loot.X - _x, loot.Y - _y);
            return toLoot.Length() > LootStandDistance ? toLoot : Vector2.Zero;
        }

        var (tx, ty) = _tourPoints[_tourIndex];
        var toPoint = new Vector2(tx - _x, ty - _y);
        if (toPoint.Length() < TourPointReach)
        {
            _tourIndex = (_tourIndex + 1) % _tourPoints.Length;
        }

        return toPoint;
    }

    // --goto: 도착한 뒤에는 손으로 움직일 수 있다.
    private Vector2 GotoDirection((float X, float Y) point, float dt)
    {
        var toPoint = new Vector2(point.X - _x, point.Y - _y);
        if (toPoint.Length() > _myClass.MoveSpeed * dt)
        {
            return toPoint;
        }

        // 딱 맞춰 선다: 넘어가 되돌아오며 떨지 않게
        (_x, _y) = point;
        _isMoveDirty = true;
        _steppedAt = Now;
        _hasReachedGoto = true;
        return Vector2.Zero;
    }

    /// <summary>화면 기준 WASD·방향키 입력(x 오른쪽, y 위쪽). 채팅 입력 중엔 0.</summary>
    private Vector2 KeyMoveInput()
    {
        if (UiKit.IsTyping(GetViewport()))
        {
            return Vector2.Zero;
        }

        var input = Vector2.Zero;
        if (Input.IsPhysicalKeyPressed(Key.A) || Input.IsPhysicalKeyPressed(Key.Left)) input.X -= 1;
        if (Input.IsPhysicalKeyPressed(Key.D) || Input.IsPhysicalKeyPressed(Key.Right)) input.X += 1;
        if (Input.IsPhysicalKeyPressed(Key.W) || Input.IsPhysicalKeyPressed(Key.Up)) input.Y += 1;
        if (Input.IsPhysicalKeyPressed(Key.S) || Input.IsPhysicalKeyPressed(Key.Down)) input.Y -= 1;
        return input;
    }

    private static bool IsRunKeyHeld() => Input.IsPhysicalKeyPressed(Key.Shift);

    private Vector2 LastMoveDirection()
    {
        var input = KeyMoveInput();
        return ScreenToGround(input == Vector2.Zero ? new Vector2(0, 1) : input);
    }
}
