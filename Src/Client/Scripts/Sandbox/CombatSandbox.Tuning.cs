using Godot;

namespace GameClient.Sandbox;

/// <summary>
/// 전투 샌드박스 화면의 조정 값(움직임·타이밍·거리·연출 수치)을 한곳에 모았다. 거리는 m, 시간은 초.
/// 기술 하나하나의 값은 <see cref="SandboxSkill"/>(기사)·<see cref="SandboxKit"/>(마법사) 위쪽에 있다.
/// </summary>
public sealed partial class CombatSandbox
{
    private const float CharacterHeight = 1.7f;
    private const float PlayerRadius = 0.4f;
    private const float WalkSpeed = 2.4f;
    private const float RunSpeed = 5.5f;
    private const double DoubleTapWindow = 0.25;
    private const float RollDistance = 4.5f;
    private const float RollAnimSpeed = 1.3f;
    // 구르기 길이의 이 비율까지 미끄러지고 나머지는 일어서기
    private const double RollMoveUntil = 0.75;
    // 이 비율부터 기술·이동으로 끊는다
    private const double RollCancelAt = 0.8;
    // 회피 점멸 뒤 굳는 시간(구르기 1.1초보다 짧다)
    private const double DodgeBlinkSeconds = 0.3;
    // 끊을 수 없을 때 누른 입력을 이만큼 기억했다가 쓴다
    private const double BufferWindow = 0.35;
    // 돌진이 이만큼 가까워지면 닿은 것
    private const float ContactGap = 0.35f;
    // 투사체가 나가는 높이
    private const float HandHeight = 1.2f;
    private const float HitStopTimeScale = 0.05f;
    private const double ShakeSeconds = 0.15;
    // 앞 동작을 끊을 수 있게 된 뒤 다음까지
    private const double DemoGap = 0.6;
    // 입력 기억의 우클릭
    private const Int32 Basic = -2;
    private const Int32 MaxSlots = 9;

    // 왕복 지연(L 키로 0 → 작게 → 중간 → 크게 → 0)
    private const double SmallLatencySeconds = 0.05;
    private const double MediumLatencySeconds = 0.1;
    private const double LargeLatencySeconds = 0.2;
    private const Int32 MsPerSecond = 1000;

    // 애니메이션을 섞는 시간: 동작 시작, 멈춰 서기, 걷기·달리기, 마법 자세(손 든 채 idle), 손 들기·내리기
    private const double ActionBlendSeconds = 0.05;
    private const double StopBlendSeconds = 0.15;
    private const double MoveBlendSeconds = 0.12;
    private const double SpellIdleBlendSeconds = 0.1;
    private const double SpellArmBlendSeconds = 0.08;

    // 조준: 몸을 돌리는 빠르기, 시연에서 누르고 있는 시간
    private const float AimTurnRate = 20f;
    private const double DemoAimHoldSeconds = 0.5;
    // 마우스 자리 고리
    private const float AimMarkerInnerRadius = 0.25f;
    private const float AimMarkerOuterRadius = 0.32f;
    private const Int32 AimMarkerRings = 24;
    private const float AimMarkerAlpha = 0.5f;
    private const float AimMarkerFlatScale = 0.1f;
    private const float AimMarkerLift = 0.03f;

    // 마법 연출: 날아가는 구(화염구·운석·마법 화살), 닿는 높이, 터짐, 점멸
    private const float FireballOrbRadius = 0.3f;
    private const float MeteorOrbRadius = 1.1f;
    private const float BoltOrbRadius = 0.12f;
    private const float FlyLandHeight = 0.3f;
    // 끌어당기기 터짐은 범위의 이 비율만
    private const float PullBurstRadiusRatio = 0.5f;
    private const double BurstSeconds = 0.35;
    private const double MeteorBurstSeconds = 0.6;
    private const float BlinkBurstRadius = 1.2f;
    private const double BlinkBurstSeconds = 0.25;
    // 손(투사체·번개가 나가는 자리)은 몸 앞으로 이만큼
    private const float HandForward = 0.5f;
    // 번개가 닿는·불꽃이 튀는 높이(가슴)
    private const float ChestHeight = 0.9f;
    // 빗나간 번개는 앞으로 이만큼, 아래로 이만큼
    private const float MissLightningLength = 4f;
    private const float MissLightningDrop = 0.6f;
    // 던지기: 여러 개면 0~1 을 이만큼 빼 가운데를 맞춘다, 몸에서 이만큼 앞에서 나간다
    private const float SpreadCenterRatio = 0.5f;
    private const float ThrowStartForward = 0.4f;

    // 불꽃(Game/HitFeel 에 같은 값이 있다 -- 여기서 맞춰 옮긴 값)
    private const Int32 SparksPerHit = 10;
    private const float SparkRadius = 0.04f;
    private const float SparkHeight = 0.08f;
    private const Int32 SparkRadialSegments = 6;
    private const Int32 SparkRings = 3;
    // 때린 쪽 면으로 비키는 거리
    private const float SparkToward = 0.3f;
    // 아래로는 조금만 튄다
    private const double SparkMinUp = -0.3;
    private const double SparkMinDistance = 0.5;
    private const double SparkMaxDistance = 1.0;
    private const double SparkSeconds = 0.25;

    // 카메라: 시야각(도), 따라가는 빠르기, 휠 확대 한 칸·최소·최대 배율
    private const Int32 CameraFov = 55;
    private const float CameraFollowRate = 8f;
    private const float ZoomStep = 0.1f;
    private const float MinZoom = 0.5f;
    private const float MaxZoom = 2.5f;

    // 장면: 바닥 한 변, 처음 서는 자리(z), 허수아비 키
    private const Int32 GroundSize = 80;
    private const Int32 PlayerStartZ = 3;
    private const float DummyHeight = 1.5f;
    // 허수아비가 앞(이 각도 안)에 있어야 돌진이 닿은 것으로 본다
    private const Int32 FacingDummyDegrees = 60;
    private const float MinLengthSquared = 0.0001f;
    // 카메라 광선이 바닥과 거의 나란하면 마우스 자리를 구하지 않는다
    private const float FlatRayEpsilon = 0.0001f;
    // 두 번 누르기 기록을 지울 때 넣는 아주 오래 전 시각
    private const Int32 LongAgoSeconds = -10;
    private const Int32 DpsWindowSeconds = 5;

    // 시연: 과녁에서 떨어져 서는 거리(부채꼴 기술, 투사체·마법·연쇄, 근접)
    private const float DemoConeDistance = 4f;
    private const float DemoRangedDistance = 7f;
    private const float DemoMeleeDistance = 1.4f;

    private static readonly double[] s_latencies = [0, SmallLatencySeconds, MediumLatencySeconds, LargeLatencySeconds];

    // 움직임이 보이게 둘레에 흩어 둔 소품
    private static readonly Vector3 s_rockMediumAt = new(-6f, 0, -4f);
    private static readonly Vector3 s_crateAt = new(5f, 0, -6f);
    private static readonly Vector3 s_barrelAt = new(7f, 0, 3f);
    private static readonly Vector3 s_rockSmallAt = new(-4f, 0, 6f);
    private static readonly Vector3 s_fenceAt = new(0f, 0, -10f);
    private static readonly Vector3 s_bushAt = new(-9f, 0, 1f);
    // 첫 허수아비(가운데, Vector3.Zero) 말고 나머지 셋. 연쇄 거리(5m) 안에 둔다
    private static readonly Vector3 s_leftDummyHome = new(-3f, 0, -1.5f);
    private static readonly Vector3 s_rightDummyHome = new(3f, 0, -2f);
    private static readonly Vector3 s_backDummyHome = new(0.5f, 0, -4.5f);
    // 운석이 떨어지기 시작하는 자리(떨어질 곳 기준)
    private static readonly Vector3 s_meteorFallOffset = new(-3f, 16f, 2f);
    // 카메라 자리(나 기준, 확대 배율을 곱한다)
    private static readonly Vector3 s_cameraOffset = new(0, 8f, 7.5f);
}
