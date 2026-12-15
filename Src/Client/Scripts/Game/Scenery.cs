using Godot;

namespace GameClient.Game;

/// <summary>하늘·햇빛처럼 로그인 화면과 월드 화면이 같이 쓰는 배경.</summary>
public static class Scenery
{
    private const float SkyAmbientEnergy = 0.9f;
    private const float SkyGlowIntensity = 0.4f;
    private static readonly Vector3 s_sunRotationDegrees = new(-55, -35, 0);
    private const float SunEnergy = 1.2f;
    private const Int32 SunShadowMaxDistance = 60;

    public static void AddSkyAndSun(Node parent)
    {
        var sky = new ProceduralSkyMaterial
        {
            SkyTopColor = new Color("#3a6ea5"),
            SkyHorizonColor = new Color("#a9c7e0"),
            GroundBottomColor = new Color("#2b3a2e"),
            GroundHorizonColor = new Color("#a9c7e0"),
        };
        parent.AddChild(new WorldEnvironment
        {
            Environment = new Godot.Environment
            {
                BackgroundMode = Godot.Environment.BGMode.Sky,
                Sky = new Sky { SkyMaterial = sky },
                AmbientLightSource = Godot.Environment.AmbientSource.Sky,
                AmbientLightEnergy = SkyAmbientEnergy,
                TonemapMode = Godot.Environment.ToneMapper.Filmic,
                SsaoEnabled = true,
                GlowEnabled = true,
                GlowIntensity = SkyGlowIntensity,
            },
        });

        parent.AddChild(new DirectionalLight3D
        {
            RotationDegrees = s_sunRotationDegrees,
            LightEnergy = SunEnergy,
            ShadowEnabled = true,
            DirectionalShadowMaxDistance = SunShadowMaxDistance,
        });
    }
}
