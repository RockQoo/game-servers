using Godot;

namespace GameClient.Game;

/// <summary>하늘·햇빛처럼 로그인 화면과 월드 화면이 같이 쓰는 배경.</summary>
public static class Scenery
{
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
                AmbientLightEnergy = 0.9f,
                TonemapMode = Godot.Environment.ToneMapper.Filmic,
                SsaoEnabled = true,
                GlowEnabled = true,
                GlowIntensity = 0.4f,
            },
        });

        parent.AddChild(new DirectionalLight3D
        {
            RotationDegrees = new Vector3(-55, -35, 0),
            LightEnergy = 1.2f,
            ShadowEnabled = true,
            DirectionalShadowMaxDistance = 60,
        });
    }
}
