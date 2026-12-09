using Godot;

// GameData 의 Godot 쪽 조각이라 네임스페이스가 GameClient.Net 이다. 봇·테스트는 이 파일을 링크하지 않는다(Godot 이 없다).
namespace GameClient.Net;

public sealed partial class GameData
{
    /// <summary>res:// 밖이라 절대 경로로 연다. 저장소에서 바로 띄우는 확인용이라 내보내기(export)는 생각하지 않는다.</summary>
    public static string DefaultDir =>
        Path.GetFullPath(Path.Combine(ProjectSettings.GlobalizePath("res://"), "..", "..", "Shared", "Data"));

    // PostLoad 뒤, 전역에 두기 전에 불린다.
    partial void Verify()
    {
        static bool ModelExists(string model) => ResourceLoader.Exists($"res://Assets/Models/{model}.glb");
        MonsterTable.CheckModels(ModelExists);
        ClassTable.CheckModels(ModelExists);
        PropTable.CheckModels(ModelExists);
        NpcTable.CheckModels(ModelExists);
    }
}
