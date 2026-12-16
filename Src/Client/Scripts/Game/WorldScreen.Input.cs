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

        // 커서 아래 상점 주인·봇이 먼저다. 빈 바닥이면 기본 공격(대상이 없어도 보는 방향으로).
        if (@event is InputEventMouseButton { Pressed: true, ButtonIndex: MouseButton.Left } click
            && !TryClickNpc(click.Position) && !TrySelectBotAt(click.Position))
        {
            PressBasicAttack();
        }
    }

    private void HandleActionKey(InputEventKey key)
    {
        switch (key.PhysicalKeycode)
        {
            case Key.Space:
                TryDodge(LastMoveDirection());
                break;
            case >= Key.Key1 and <= Key.Key9:
                UseQuickSlot((Int32)(key.PhysicalKeycode - Key.Key1));
                break;
            case Key.Key0:
                UseQuickSlot(QuickSlotLayout.Count - 1);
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
            case Key.K:
                _hud.ToggleSkills();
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
            case Key.J:
                _hitFeel.IsShakeOn = !_hitFeel.IsShakeOn;
                _hud.AddSystemLine(_hitFeel.IsShakeOn ? "화면 흔들림을 켰습니다. (J로 끄기)" : "화면 흔들림을 껐습니다.");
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
                _hud.AddSystemLine(_isPvpOn ? "PvP를 켰습니다. 자동 공격이 가장 가까운 플레이어도 고릅니다(경계 너머 포함). (P로 끄기)"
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

        var step = direction.Normalized() * (Packets.DodgeDistance - DodgeDistanceMargin);
        var to = (X: Math.Clamp(_x + step.X, WorldEdgeMargin, ZoneLayout.WorldMaxX - WorldEdgeMargin),
            Y: Math.Clamp(_y + step.Y, WorldEdgeMargin, ZoneLayout.WorldMaxY - WorldEdgeMargin));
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
        _combo.Reset();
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
}
