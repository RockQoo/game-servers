using GameClient.Net;
using GameClient.Ui;
using Godot;

namespace GameClient.Game;

public partial class WorldScreen
{
    public override void _UnhandledInput(InputEvent @event)
    {
        HandleMouseInput(@event);

        if (@event is not InputEventKey { Pressed: true, Echo: false } key || UiKit.IsTyping(GetViewport()))
        {
            return;
        }

        if (TryDoubleTapDodge(key.PhysicalKeycode))
        {
            return;
        }

        HandleActionKey(key);
        HandleWindowKey(key);
        HandleToggleKey(key);
        HandleOfflineKey(key);
    }

    private void HandleMouseInput(InputEvent @event)
    {
        if (@event is InputEventMouseButton { Pressed: true } wheel)
        {
            if (wheel.ButtonIndex == MouseButton.WheelUp)
            {
                Zoom = Mathf.Clamp(Zoom - ZoomStep, MinZoom, MaxZoom);
            }
            else if (wheel.ButtonIndex == MouseButton.WheelDown)
            {
                Zoom = Mathf.Clamp(Zoom + ZoomStep, MinZoom, MaxZoom);
            }
        }

        // 누름 상태는 이벤트의 버튼 마스크로 본다: 놓기가 UI 에 먹혀도 회전이 붙어 남지 않게.
        if (@event is InputEventMouseMotion drag && (drag.ButtonMask & MouseButtonMask.Right) != 0)
        {
            _cameraYaw = Mathf.Wrap(_cameraYaw - (drag.Relative.X * CameraTurnPerPixel), -Mathf.Pi, Mathf.Pi);
        }

        if (@event is InputEventMouseButton { Pressed: true, ButtonIndex: MouseButton.Left } click
            && !TryClickNpc(click.Position))
        {
            SelectBotAt(click.Position);
        }
    }

    private void HandleActionKey(InputEventKey key)
    {
        switch (key.PhysicalKeycode)
        {
            case Key.Space:
                TryDodge(LastMoveDirection());
                break;
            case Key.Key1:
                TryAttackNearest(0);
                break;
            case Key.Key2:
                TryAttackNearest(1);
                break;
            case Key.Key3:
                TryAttackNearest(2);
                break;
            case Key.Key4:
                TryAttackNearest(Key4SkillSlot);
                break;
            case Key.Key5:
                UsePotion(isMpPotion: false);
                break;
            case Key.Key6:
                UsePotion(isMpPotion: true);
                break;
        }
    }

    private void HandleWindowKey(InputEventKey key)
    {
        switch (key.PhysicalKeycode)
        {
            case Key.Enter or Key.KpEnter:
                _hud.FocusChat();
                GetViewport().SetInputAsHandled();
                break;
            case Key.I:
                _hud.ToggleBag();
                break;
            case Key.M:
                _hud.ToggleMail();
                break;
            case Key.Escape:
                _hud.CloseWindows();
                break;
            case Key.F:
                InteractShop();
                break;
        }
    }

    private void HandleToggleKey(InputEventKey key)
    {
        switch (key.PhysicalKeycode)
        {
            case Key.H:
                _hitFeel.IsHitStopOn = !_hitFeel.IsHitStopOn;
                _hud.AddSystemLine(_hitFeel.IsHitStopOn ? "히트스톱을 켰습니다(내가 때리거나 맞으면 잠깐 멈칫). (H로 끄기)" : "히트스톱을 껐습니다.");
                break;
            case Key.K:
                _hitFeel.IsShakeOn = !_hitFeel.IsShakeOn;
                _hud.AddSystemLine(_hitFeel.IsShakeOn ? "화면 흔들림을 켰습니다. (K로 끄기)" : "화면 흔들림을 껐습니다.");
                break;
            case Key.F2:
                _isTouring = !_isTouring;
                _hud.AddSystemLine(_isTouring ? $"자동 순회를 켰습니다. 존 {string.Join("→", TourZones())}을 돕니다. (F2로 끄기)"
                        : "자동 순회를 껐습니다.");
                break;
            case Key.F3:
                _aoi.Visible = !_aoi.Visible;
                _hud.AddSystemLine(_aoi.Visible
                    ? "시야 격자를 켰습니다. 빨강 내 칸, 노랑 Near(틱마다·전투까지), 파랑 Far(위치 200ms마다·죽음·부활만). 카메라가 5x5가 보이게 멀어집니다."
                    : "시야 격자를 껐습니다. 카메라가 가까이 돌아옵니다.");
                break;
            case Key.F4:
                _combat.Visible = !_combat.Visible;
                _hud.AddSystemLine(_combat.Visible
                    ? "전투 표시를 켰습니다. 주황·하늘 원 = 기본 공격(근거리·원거리) 사거리, 흰 선 = 화면 위치, 초록 = 서버가 판정한 위치, 빨강 X = 거절."
                    : "전투 표시를 껐습니다.");
                break;
            case Key.F7:
                _isBotPanelOn = !_isBotPanelOn;
                _hud.AddSystemLine(_isBotPanelOn
                    ? "봇 패널을 켰습니다. 고른 봇(클릭), 없으면 가장 가까운 봇의 행동 트리 가지를 보여 줍니다."
                    : "봇 패널을 껐습니다.");
                break;
            case Key.P:
                _isPvpOn = !_isPvpOn;
                _hud.AddSystemLine(_isPvpOn ? "PvP를 켰습니다. 1·2가 가장 가까운 플레이어도 때립니다(경계 너머 포함). (P로 끄기)"
                        : "PvP를 껐습니다. 몬스터만 때립니다.");
                break;
        }
    }

    private void HandleOfflineKey(InputEventKey key)
    {
        switch (key.PhysicalKeycode)
        {
            case Key.F5:
                if (key.ShiftPressed)
                {
                    ClearWaypoints();
                }
                else
                {
                    AddWaypointHere();
                }

                break;
            case Key.F6:
                StartOffline();
                break;
        }
    }

    // 회피 예측: 보내는 즉시 도착 자리로 옮긴다. 아직 안 보낸 걸음을 먼저 보내 서버가 회피 거리를 지금 자리에서 재게 한다.
    // 서버가 거절하면 Z2CMoveCorrect 가 평소처럼 되돌린다.
    private void TryDodge(Vector2 direction)
    {
        if (_myHp <= 0 || direction == Vector2.Zero || Now < _dodgeReadyAt
            || _main.Link is not { IsConnected: true } link)
        {
            return;
        }

        if (_isMoveDirty)
        {
            link.Send(PacketId.C2ZMove, Packets.Move(_x, _y));
        }

        const float edge = 0.01f;
        var step = direction.Normalized() * (Packets.DodgeDistance - DodgeDistanceMargin);
        var to = (X: Math.Clamp(_x + step.X, edge, ZoneLayout.WorldMaxX - edge),
            Y: Math.Clamp(_y + step.Y, edge, ZoneLayout.WorldMaxY - edge));
        link.Send(PacketId.C2ZDodge, new Packets.C2ZDodge(new Packets.Position(to.X, to.Y)).ToBytes());
        _hud.IncrementSent();

        (_x, _y) = to;
        _isMoveDirty = false;
        _moveSentAt = Now;
        _steppedAt = Now;
        _dodgeReadyAt = Now + DodgeCooldownSeconds;
        _dodgeLockUntil = Now + DodgeLockSeconds;
        _dodgeInvulnUntil = Now + (Packets.DodgeInvulnMs / SkillSpec.MsPerSecond);
        _dodges++;
        _mine?.Dodge(ToWorld(to.X, to.Y), isBlink: _myClass.Key == "mage");
    }

    // WASD 두 번 = 그 방향으로 회피(샌드박스와 같은 조작).
    private bool TryDoubleTapDodge(Key key)
    {
        Vector2? screen = key switch
        {
            Key.W or Key.Up => new Vector2(0, 1),
            Key.S or Key.Down => new Vector2(0, -1),
            Key.A or Key.Left => new Vector2(-1, 0),
            Key.D or Key.Right => new Vector2(1, 0),
            _ => null,
        };
        if (screen is not { } pressed)
        {
            return false;
        }

        var isDoubleTap = key == _lastTapKey && Now - _lastTapAt <= DoubleTapSeconds;
        (_lastTapKey, _lastTapAt) = isDoubleTap ? (Key.None, LongAgoSeconds) : (key, Now);
        if (isDoubleTap)
        {
            TryDodge(ScreenToGround(pressed));
        }

        return isDoubleTap;
    }

    private Vector2 LastMoveDirection()
    {
        var input = Vector2.Zero;
        if (Input.IsPhysicalKeyPressed(Key.A) || Input.IsPhysicalKeyPressed(Key.Left)) input.X -= 1;
        if (Input.IsPhysicalKeyPressed(Key.D) || Input.IsPhysicalKeyPressed(Key.Right)) input.X += 1;
        if (Input.IsPhysicalKeyPressed(Key.W) || Input.IsPhysicalKeyPressed(Key.Up)) input.Y += 1;
        if (Input.IsPhysicalKeyPressed(Key.S) || Input.IsPhysicalKeyPressed(Key.Down)) input.Y -= 1;
        return input == Vector2.Zero ? ScreenToGround(new Vector2(0, 1)) : ScreenToGround(input);
    }

    private void MoveLocal(float dt)
    {
        dt = MoveCorrection.ClampStepSeconds(dt);
        var direction = Vector2.Zero;
        if (_myHp <= 0)
        {
            // 쓰러진 동안은 서버도 이동을 받지 않는다
            return;
        }

        if (Now < _dodgeLockUntil)
        {
            // 구르는 중·밀린 직후: 서버가 정한 자리에서 다시 걷는다
            return;
        }

        if (OfflineDemoDirection() is { } demo)
        {
            direction = demo;
        }
        else if (ShopWalkDirection() is { } toShop)
        {
            direction = toShop;
        }
        else if (_isTouring)
        {
            // 룻 바로 위에 서면 멈춰서 줍기 결과를 기다린다.
            if (NearestLoot() is { } loot)
            {
                var toLoot = new Vector2(loot.X - _x, loot.Y - _y);
                direction = toLoot.Length() > 1f ? toLoot.Normalized() : Vector2.Zero;
            }
            else
            {
                var (tx, ty) = _tourPoints[_tourIndex];
                var toPoint = new Vector2(tx - _x, ty - _y);
                if (toPoint.Length() < 2f)
                {
                    _tourIndex = (_tourIndex + 1) % _tourPoints.Length;
                }

                direction = toPoint.Normalized();
            }
        }
        else if (_main.Options.Goto is { } point && !_hasReachedGoto)
        {
            // --goto: 도착한 뒤에는 손으로 움직일 수 있다.
            var toPoint = new Vector2(point.X - _x, point.Y - _y);
            if (toPoint.Length() <= _myClass.MoveSpeed * dt)
            {
                // 딱 맞춰 선다: 넘어가 되돌아오며 떨지 않게
                (_x, _y) = point;
                _isMoveDirty = true;
                _steppedAt = Now;
                _hasReachedGoto = true;
                return;
            }

            direction = toPoint;
        }
        else if (!UiKit.IsTyping(GetViewport()))
        {
            if (Input.IsPhysicalKeyPressed(Key.A) || Input.IsPhysicalKeyPressed(Key.Left)) direction.X -= 1;
            if (Input.IsPhysicalKeyPressed(Key.D) || Input.IsPhysicalKeyPressed(Key.Right)) direction.X += 1;
            if (Input.IsPhysicalKeyPressed(Key.W) || Input.IsPhysicalKeyPressed(Key.Up)) direction.Y += 1;
            if (Input.IsPhysicalKeyPressed(Key.S) || Input.IsPhysicalKeyPressed(Key.Down)) direction.Y -= 1;
            direction = ScreenToGround(direction);
        }

        if (direction == Vector2.Zero)
        {
            return;
        }

        direction = direction.Normalized() * _myClass.MoveSpeed * dt;
        // 월드 밖 좌표는 맡는 존이 없어 서버가 이동을 처리할 곳을 못 찾는다.
        const float edge = 0.01f;
        _x = Math.Clamp(_x + direction.X, edge, ZoneLayout.WorldMaxX - edge);
        _y = Math.Clamp(_y + direction.Y, edge, ZoneLayout.WorldMaxY - edge);
        _isMoveDirty = true;
        _steppedAt = Now;
    }
}
