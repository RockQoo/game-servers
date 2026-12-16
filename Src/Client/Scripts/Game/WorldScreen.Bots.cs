using GameClient.Net;
using GameClient.Ui;
using Godot;

namespace GameClient.Game;

/// <summary>
/// 오프라인 모드(경로 찍기·시작)와 서버 봇 보기(머리 위 상태·봇 패널). 서버가 봇에 대해 보내는 것은 출현 정보의 봇 종류·상태와
/// 상태 통지(Z2CBotStateNotify)뿐이다. 자세히: Docs/offline-mode.html
/// </summary>
public partial class WorldScreen
{
    // 클릭한 자리에서 이 거리 안의 봇을 고른다
    private const float BotPickRadius = 4f;
    // 입장 뒤 이만큼 서 있다가 경로를 찍으러 간다(입장 화면을 보이게)
    private const double OfflineDemoStartDelay = 1.5;
    // 경로 표식(원판·번호·잇는 선), 미터
    private const float PathDiscRadius = 0.7f;
    private const float PathDiscHeight = 0.05f;
    private const float PathDiscAlpha = 0.8f;
    private const float PathMarkerLift = 0.03f;
    private const float PathNumberHeight = 1.2f;
    private const Int32 PathNumberFontSize = 40;
    private const float PathLineWidth = 0.12f;
    private const float PathLineThickness = 0.03f;

    private readonly List<Packets.Position> _offlineWaypoints = [];
    private Node3D _pathMarkers = null!;
    private bool _isBotPanelOn;
    private Int64? _selectedBot;
    private Int32 _botStateNotifies;
    private readonly HashSet<Int64> _seenOfflineBotIds = [];
    private readonly HashSet<Int64> _seenDevBotIds = [];
    // 요약: none | sent | accepted | 오류 번호
    private string _offlineStart = "none";

    // --offline-demo: 입장 존 가운데 둘레 네 점을 걸어가며 찍고 시작한다.
    private (float X, float Y)[]? _demoWaypoints;
    private Int32 _demoIndex;
    private double _demoStartAt = -1;

    private void NoteBotSeen(Int64 unitId, BotKind kind)
    {
        if (kind == BotKind.Offline && _seenOfflineBotIds.Add(unitId))
        {
            Main.Log($"오프라인 봇 발견 unit={unitId}");
        }
        else if (kind == BotKind.Dev && _seenDevBotIds.Add(unitId))
        {
            Main.Log($"개발 봇 발견 unit={unitId}");
        }
    }

    private void OnBotStateNotify(Packets.Z2CBotStateNotify notify)
    {
        _botStateNotifies++;
        NoteBotSeen(notify.UnitId, notify.BotKind);
        if (_others.TryGetValue(notify.UnitId, out var other))
        {
            other.SetBot(notify.BotKind, notify.BotState);
        }
    }

    // ---- 경로와 시작 ----

    private void AddWaypointHere()
    {
        if (!_hasEntered)
        {
            return;
        }

        if (!BotDisplay.TryAddWaypoint(_offlineWaypoints, _x, _y))
        {
            _hud.AddSystemLine(_offlineWaypoints.Count >= BotDisplay.MaxWaypoints
                ? $"경로 지점은 {BotDisplay.MaxWaypoints}개까지입니다."
                : "바로 앞 지점과 너무 가깝습니다. 조금 걸어간 뒤 찍으세요.");
            return;
        }

        AddPathMarker(_offlineWaypoints.Count, _x, _y);
        _hud.AddSystemLine($"경로 지점 {_offlineWaypoints.Count}: ({_x:F0}, {_y:F0}). F6 으로 오프라인 시작.");
        Main.Log($"경로 지점 {_offlineWaypoints.Count} ({_x:F1},{_y:F1})");
    }

    private void ClearWaypoints()
    {
        _offlineWaypoints.Clear();
        foreach (var marker in _pathMarkers.GetChildren())
        {
            marker.QueueFree();
        }

        _hud.AddSystemLine("오프라인 경로를 지웠습니다.");
    }

    // 바닥에 번호 원판을 놓고 앞 지점과 선으로 잇는다(봇이 이 순서로 돌고 끝에서 처음으로 돌아간다).
    private void AddPathMarker(Int32 number, float x, float y)
    {
        var at = ToWorld(x, y);
        var disc = new MeshInstance3D
        {
            Mesh =
                new CylinderMesh { TopRadius = PathDiscRadius, BottomRadius = PathDiscRadius, Height = PathDiscHeight },
            MaterialOverride = new StandardMaterial3D
            {
                AlbedoColor = UiKit.Info with { A = PathDiscAlpha },
                EmissionEnabled = true,
                Emission = UiKit.Info,
                Transparency = BaseMaterial3D.TransparencyEnum.Alpha,
                ShadingMode = BaseMaterial3D.ShadingModeEnum.Unshaded,
            },
            Position = at + new Vector3(0, PathMarkerLift, 0),
        };
        _pathMarkers.AddChild(disc);
        _pathMarkers.AddChild(UiKit.Nameplate($"{number}", at + new Vector3(0, PathNumberHeight, 0), UiKit.Info,
            PathNumberFontSize));

        if (_offlineWaypoints.Count >= 2)
        {
            var previous = _offlineWaypoints[^2];
            var from = ToWorld(previous.X, previous.Y);
            var length = from.DistanceTo(at);
            var line = new MeshInstance3D
            {
                Mesh = new BoxMesh { Size = new Vector3(PathLineWidth, PathLineThickness, length) },
                MaterialOverride = new StandardMaterial3D
                {
                    AlbedoColor = UiKit.Info,
                    ShadingMode = BaseMaterial3D.ShadingModeEnum.Unshaded
                },
                Position = ((from + at) / 2) + new Vector3(0, PathMarkerLift, 0),
            };
            _pathMarkers.AddChild(line);
            line.LookAt(at + new Vector3(0, PathMarkerLift, 0), Vector3.Up);
        }
    }

    // 공격 기술은 1번 키(기본 공격)다. 서버가 존에서 다시 검사한다.
    private void StartOffline()
    {
        if (!_hasEntered || _main.Link is not { IsConnected: true } link)
        {
            return;
        }

        if (_offlineWaypoints.Count == 0)
        {
            // 경로가 없으면 지금 자리 하나: 그 자리에 서서 둘레를 사냥한다
            AddWaypointHere();
        }

        var skill = _myClass.BasicAttack;
        link.Send(PacketId.C2WOfflineStart, new Packets.C2WOfflineStart([.. _offlineWaypoints], skill.Id).ToBytes());
        _hud.IncrementSent();
        _offlineStart = "sent";
        _hud.AddSystemLine($"오프라인 모드를 요청했습니다(경로 {_offlineWaypoints.Count}개, 공격 {skill.Name}).");
        Main.Log($"오프라인 시작 요청 waypoints={_offlineWaypoints.Count} skill={skill.Id}");
    }

    private void OnOfflineStartResult(ErrorCode errorCode)
    {
        if (errorCode != ErrorCode.Success)
        {
            _offlineStart = ((Int32)errorCode).ToString();
            _hud.AddSystemLine($"오프라인 모드를 시작하지 못했습니다: {ErrorText.Describe((Int32)errorCode)}");
            Main.Log($"오프라인 시작 거절 error={(Int32)errorCode}");
            return;
        }

        _offlineStart = "accepted";
        Main.Log($"오프라인 시작 수락 waypoints={_offlineWaypoints.Count}");
        // 연결을 닫으면 World 가 이 접속을 내보내고, BotServer 의 봇이 토큰으로 같은 캐릭터에 들어온다(앞 접속이 나가는 동안은 306 재시도).
        _main.StopAutoLogin();
        _main.ShowLogin("오프라인 모드로 넘겼습니다. 서버 봇이 캐릭터를 조종합니다. 다시 로그인하면 봇이 물러납니다.");
    }

    // ---- 봇 고르기와 패널 ----

    /// <summary>커서 아래 봇을 고르면 true. 빈 바닥이면 고른 봇을 풀고 false(좌클릭이 기본 공격으로 넘어간다).</summary>
    private bool TrySelectBotAt(Vector2 screenPosition)
    {
        if (!_hasEntered || GroundAt(screenPosition) is not { } point)
        {
            return false;
        }

        var (x, y) = point;
        Int64? picked = null;
        var best = BotPickRadius * BotPickRadius;
        foreach (var (unitId, other) in _others)
        {
            var distance = ((other.X - x) * (other.X - x)) + ((other.Y - y) * (other.Y - y));
            if (other.BotKind != BotKind.None && distance < best)
            {
                (picked, best) = (unitId, distance);
            }
        }

        if (picked != _selectedBot)
        {
            _selectedBot = picked;
            if (picked is { } id)
            {
                _hud.AddSystemLine($"봇 {_others[id].Name} 을(를) 골랐습니다. 빈 바닥을 누르면 가장 가까운 봇으로 돌아갑니다.");
            }
        }

        return picked is not null;
    }

    private void UpdateBotPanel()
    {
        if (!_isBotPanelOn)
        {
            _hud.SetBotPanel(null, BotState.None);
            return;
        }

        var target = BotDisplay.ChooseTarget(_selectedBot,
            _others.Where(pair => pair.Value.BotKind != BotKind.None)
                .Select(pair => (pair.Key, pair.Value.X, pair.Value.Y)), _x, _y);
        if (target is not { } id || !_others.TryGetValue(id, out var bot))
        {
            _hud.SetBotPanel(null, BotState.None);
            return;
        }

        _hud.SetBotPanel($"{bot.Name} {BotDisplay.KindTag(bot.BotKind)}", bot.BotState);
    }

    // ---- 데모 ----

    private Vector2? OfflineDemoDirection()
    {
        if (!_main.Options.IsOfflineDemoEnabled || _offlineStart != "none" || !_hasSnapshot)
        {
            return null;
        }

        if (_demoWaypoints is null)
        {
            _demoWaypoints = OfflineDemoRoute(_zoneId);
            _demoStartAt = Now + OfflineDemoStartDelay;
            _hud.AddSystemLine("데모: 옆 사냥터와의 경계에 걸친 네 지점을 걸어가며 경로를 찍고 오프라인 모드를 시작합니다.");
        }

        if (Now < _demoStartAt)
        {
            return Vector2.Zero;
        }

        if (_demoIndex >= _demoWaypoints.Length)
        {
            StartOffline();
            return Vector2.Zero;
        }

        var (tx, ty) = _demoWaypoints[_demoIndex];
        var toPoint = new Vector2(tx - _x, ty - _y);
        if (toPoint.Length() < 1f)
        {
            AddWaypointHere();
            _demoIndex++;
            return Vector2.Zero;
        }

        return toPoint;
    }

    /// <summary>
    /// 입장 존(마을)에는 몬스터가 없어 봇이 사냥하지 않는다: 왼쪽(없으면 오른쪽) 존과의 경계에 걸친 네모라 봇이 사냥터 몬스터를 만나고,
    /// 경계 가운데에 선 지켜보는 사람(demo-offline.ps1 Client1 --goto)의 시야에도 든다.
    /// </summary>
    private static (float X, float Y)[] OfflineDemoRoute(UInt32 zoneId)
    {
        var (column, row) = ZoneLayout.CellOf(zoneId);
        var (_, cy) = ZoneLayout.CenterOf(zoneId);
        var hasWestZone = ZoneLayout.IdAt(column - 1, row) != 0;
        var borderX = hasWestZone ? ZoneLayout.MinXOf(zoneId) : ZoneLayout.MinXOf(zoneId) + ZoneLayout.ZoneSize;
        const float halfWidth = 20f;
        const float halfHeight = 25f;
        return [(borderX + halfWidth, cy + halfHeight), (borderX - halfWidth, cy + halfHeight),
            (borderX - halfWidth, cy - halfHeight), (borderX + halfWidth, cy - halfHeight)];
    }

    private string BotSummary()
    {
        var states = _others.Values.Where(other => other.BotKind != BotKind.None)
            .GroupBy(other => other.BotState).OrderBy(sameStateUnits => sameStateUnits.Key)
            .Select(sameStateUnits => $"{sameStateUnits.Key}:{sameStateUnits.Count()}");
        return $"botStateNotifies={_botStateNotifies} offlineBotsSeen={_seenOfflineBotIds.Count} " +
            $"devBotsSeen={_seenDevBotIds.Count} " +
               $"botStates={string.Join(",", states)} offlineStart={_offlineStart} " +
               $"waypoints={_offlineWaypoints.Count} " +
               $"botPanel={(_isBotPanelOn ? "on" : "off")}";
    }
}
