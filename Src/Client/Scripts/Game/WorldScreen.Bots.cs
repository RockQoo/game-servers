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
    private const float BotPickRadius = 4f;              // 클릭한 자리에서 이 거리 안의 봇을 고른다
    private const double OfflineDemoStartDelay = 1.5;    // 입장 뒤 이만큼 서 있다가 경로를 찍으러 간다(입장 화면을 보이게)

    private readonly List<Packets.Position> offlinePath_ = [];
    private Node3D pathMarkers_ = null!;
    private bool botPanelOn_;
    private long? selectedBot_;
    private int botStateNotifies_;
    private readonly HashSet<long> offlineBotsSeen_ = [];
    private readonly HashSet<long> devBotsSeen_ = [];
    private string offlineStart_ = "none";   // 요약: none | sent | accepted | 오류 번호

    // --offline-demo: 입장 존 가운데 둘레 네 점을 걸어가며 찍고 시작한다.
    private (float X, float Y)[]? demoRoute_;
    private int demoIndex_;
    private double demoStartAt_ = -1;

    private void NoteBotSeen(long unitId, BotKind kind)
    {
        if (kind == BotKind.Offline && offlineBotsSeen_.Add(unitId))
        {
            Main.Log($"오프라인 봇 발견 unit={unitId}");
        }
        else if (kind == BotKind.Dev && devBotsSeen_.Add(unitId))
        {
            Main.Log($"개발 봇 발견 unit={unitId}");
        }
    }

    private void OnBotStateNotify(Packets.Z2CBotStateNotify notify)
    {
        botStateNotifies_++;
        NoteBotSeen(notify.UnitId, notify.BotKind);
        if (others_.TryGetValue(notify.UnitId, out var other))
        {
            other.SetBot(notify.BotKind, notify.BotState);
        }
    }

    // ---- 경로와 시작 ----

    private void AddWaypointHere()
    {
        if (!entered_)
        {
            return;
        }

        if (!BotDisplay.TryAddWaypoint(offlinePath_, x_, y_))
        {
            hud_.AddSystemLine(offlinePath_.Count >= BotDisplay.MaxWaypoints
                ? $"경로 지점은 {BotDisplay.MaxWaypoints}개까지입니다."
                : "바로 앞 지점과 너무 가깝습니다. 조금 걸어간 뒤 찍으세요.");
            return;
        }

        AddPathMarker(offlinePath_.Count, x_, y_);
        hud_.AddSystemLine($"경로 지점 {offlinePath_.Count}: ({x_:F0}, {y_:F0}). F6 으로 오프라인 시작.");
        Main.Log($"경로 지점 {offlinePath_.Count} ({x_:F1},{y_:F1})");
    }

    private void ClearWaypoints()
    {
        offlinePath_.Clear();
        foreach (var marker in pathMarkers_.GetChildren())
        {
            marker.QueueFree();
        }

        hud_.AddSystemLine("오프라인 경로를 지웠습니다.");
    }

    // 바닥에 번호 원판을 놓고 앞 지점과 선으로 잇는다(봇이 이 순서로 돌고 끝에서 처음으로 돌아간다).
    private void AddPathMarker(int number, float x, float y)
    {
        var at = ToWorld(x, y);
        var disc = new MeshInstance3D
        {
            Mesh = new CylinderMesh { TopRadius = 0.7f, BottomRadius = 0.7f, Height = 0.05f },
            MaterialOverride = new StandardMaterial3D
            {
                AlbedoColor = UiKit.Info with { A = 0.8f },
                EmissionEnabled = true,
                Emission = UiKit.Info,
                Transparency = BaseMaterial3D.TransparencyEnum.Alpha,
                ShadingMode = BaseMaterial3D.ShadingModeEnum.Unshaded,
            },
            Position = at + new Vector3(0, 0.03f, 0),
        };
        pathMarkers_.AddChild(disc);
        pathMarkers_.AddChild(UiKit.Nameplate($"{number}", at + new Vector3(0, 1.2f, 0), UiKit.Info, 40));

        if (offlinePath_.Count >= 2)
        {
            var previous = offlinePath_[^2];
            var from = ToWorld(previous.X, previous.Y);
            var length = from.DistanceTo(at);
            var line = new MeshInstance3D
            {
                Mesh = new BoxMesh { Size = new Vector3(0.12f, 0.03f, length) },
                MaterialOverride = new StandardMaterial3D { AlbedoColor = UiKit.Info, ShadingMode = BaseMaterial3D.ShadingModeEnum.Unshaded },
                Position = ((from + at) / 2) + new Vector3(0, 0.03f, 0),
            };
            pathMarkers_.AddChild(line);
            line.LookAt(at + new Vector3(0, 0.03f, 0), Vector3.Up);
        }
    }

    // 공격 기술은 1번 키(기본 공격)다. 서버가 존에서 다시 검사한다.
    private void StartOffline()
    {
        if (!entered_ || main_.Link is not { Connected: true } link)
        {
            return;
        }

        if (offlinePath_.Count == 0)
        {
            AddWaypointHere();   // 경로가 없으면 지금 자리 하나: 그 자리에 서서 둘레를 사냥한다
        }

        var skill = myClass_.Skills.FirstOrDefault(spec => !spec.IsSelf);
        link.Send(PacketId.C2WOfflineStart, new Packets.C2WOfflineStart([.. offlinePath_], skill.Id).ToBytes());
        hud_.CountSent();
        offlineStart_ = "sent";
        hud_.AddSystemLine($"오프라인 모드를 요청했습니다(경로 {offlinePath_.Count}개, 공격 {skill.Name}).");
        Main.Log($"오프라인 시작 요청 waypoints={offlinePath_.Count} skill={skill.Id}");
    }

    private void OnOfflineStartResult(ErrorCode errorCode)
    {
        if (errorCode != ErrorCode.Success)
        {
            offlineStart_ = ((int)errorCode).ToString();
            hud_.AddSystemLine($"오프라인 모드를 시작하지 못했습니다: {ErrorText.Describe((int)errorCode)}");
            Main.Log($"오프라인 시작 거절 error={(int)errorCode}");
            return;
        }

        offlineStart_ = "accepted";
        Main.Log($"오프라인 시작 수락 waypoints={offlinePath_.Count}");
        // 연결을 닫으면 World 가 이 접속을 내보내고, BotServer 의 봇이 토큰으로 같은 캐릭터에 들어온다(앞 접속이 나가는 동안은 306 재시도).
        main_.StopAutoLogin();
        main_.ShowLogin("오프라인 모드로 넘겼습니다. 서버 봇이 캐릭터를 조종합니다. 다시 로그인하면 봇이 물러납니다.");
    }

    // ---- 봇 고르기와 패널 ----

    private void SelectBotAt(Vector2 screenPosition)
    {
        if (!entered_)
        {
            return;
        }

        var origin = camera_.ProjectRayOrigin(screenPosition);
        var normal = camera_.ProjectRayNormal(screenPosition);
        if (Mathf.IsZeroApprox(normal.Y))
        {
            return;
        }

        var ground = origin + (normal * (-origin.Y / normal.Y));
        var (x, y) = (ground.X / WorldScale, -ground.Z / WorldScale);
        long? picked = null;
        var best = BotPickRadius * BotPickRadius;
        foreach (var (unitId, other) in others_)
        {
            var distance = ((other.X - x) * (other.X - x)) + ((other.Y - y) * (other.Y - y));
            if (other.BotKind != BotKind.None && distance < best)
            {
                (picked, best) = (unitId, distance);
            }
        }

        if (picked != selectedBot_)
        {
            selectedBot_ = picked;
            if (picked is { } id)
            {
                hud_.AddSystemLine($"봇 {others_[id].Name} 을(를) 골랐습니다. 빈 바닥을 누르면 가장 가까운 봇으로 돌아갑니다.");
            }
        }
    }

    private void UpdateBotPanel()
    {
        if (!botPanelOn_)
        {
            hud_.SetBotPanel(null, BotState.None);
            return;
        }

        var target = BotDisplay.ChooseTarget(selectedBot_,
            others_.Where(pair => pair.Value.BotKind != BotKind.None).Select(pair => (pair.Key, pair.Value.X, pair.Value.Y)), x_, y_);
        if (target is not { } id || !others_.TryGetValue(id, out var bot))
        {
            hud_.SetBotPanel(null, BotState.None);
            return;
        }

        hud_.SetBotPanel($"{bot.Name} {BotDisplay.KindTag(bot.BotKind)}", bot.BotState);
    }

    // ---- 데모 ----

    private Vector2? OfflineDemoDirection()
    {
        if (!main_.Options.OfflineDemo || offlineStart_ != "none" || !snapshotSeen_)
        {
            return null;
        }

        if (demoRoute_ is null)
        {
            demoRoute_ = OfflineDemoRoute(zoneId_);
            demoStartAt_ = Now + OfflineDemoStartDelay;
            hud_.AddSystemLine("데모: 옆 사냥터와의 경계에 걸친 네 지점을 걸어가며 경로를 찍고 오프라인 모드를 시작합니다.");
        }

        if (Now < demoStartAt_)
        {
            return Vector2.Zero;
        }

        if (demoIndex_ >= demoRoute_.Length)
        {
            StartOffline();
            return Vector2.Zero;
        }

        var (tx, ty) = demoRoute_[demoIndex_];
        var toPoint = new Vector2(tx - x_, ty - y_);
        if (toPoint.Length() < 1f)
        {
            AddWaypointHere();
            demoIndex_++;
            return Vector2.Zero;
        }

        return toPoint;
    }

    /// <summary>
    /// 입장 존(마을)에는 몬스터가 없어 봇이 사냥하지 않는다: 왼쪽(없으면 오른쪽) 존과의 경계에 걸친 네모라 봇이 사냥터 몬스터를 만나고,
    /// 경계 가운데에 선 지켜보는 사람(demo-offline.ps1 Client1 --goto)의 시야에도 든다.
    /// </summary>
    private static (float X, float Y)[] OfflineDemoRoute(uint zoneId)
    {
        var (column, row) = ZoneLayout.CellOf(zoneId);
        var (_, cy) = ZoneLayout.CenterOf(zoneId);
        var west = ZoneLayout.IdAt(column - 1, row) != 0;
        var borderX = west ? ZoneLayout.MinXOf(zoneId) : ZoneLayout.MinXOf(zoneId) + ZoneLayout.ZoneSize;
        const float halfWidth = 20f;
        const float halfHeight = 25f;
        return [(borderX + halfWidth, cy + halfHeight), (borderX - halfWidth, cy + halfHeight),
            (borderX - halfWidth, cy - halfHeight), (borderX + halfWidth, cy - halfHeight)];
    }

    private string BotSummary()
    {
        var states = others_.Values.Where(other => other.BotKind != BotKind.None)
            .GroupBy(other => other.BotState).OrderBy(group => group.Key)
            .Select(group => $"{group.Key}:{group.Count()}");
        return $"botStateNotifies={botStateNotifies_} offlineBotsSeen={offlineBotsSeen_.Count} devBotsSeen={devBotsSeen_.Count} " +
               $"botStates={string.Join(",", states)} offlineStart={offlineStart_} waypoints={offlinePath_.Count} " +
               $"botPanel={(botPanelOn_ ? "on" : "off")}";
    }
}
