using Godot;

// 데이터 테이블 모음(GameClient.Net.GameData, 생성물 Net/Gen/GameData.cs + 사람 코드 Net/GameData.cs)의 Godot 쪽 조각.
// 같은 partial 클래스라 네임스페이스는 GameClient.Net 이다. 봇·테스트는 이 파일을 링크하지 않는다(Godot 이 없다).
namespace GameClient.Net;

public sealed partial class GameData
{
    /// <summary>
    /// 저장소의 <c>Shared/Data/</c>(클라이언트 프로젝트 <c>Src/Client/</c>에서 두 단계 위). Godot 의 res:// 밖이라 절대 경로로 연다 -- 저장소에서 바로 띄우는
    /// 확인용 클라이언트라 내보내기(export)는 생각하지 않는다.
    /// </summary>
    public static string DefaultDir =>
        Path.GetFullPath(Path.Combine(ProjectSettings.GlobalizePath("res://"), "..", "..", "Shared", "Data"));

    // 표 밖과 맞춰 보기(PostLoad 뒤, 전역에 두기 전): 몬스터·직업 모델 파일이 있나.
    partial void Verify()
    {
        static bool ModelExists(string model) => ResourceLoader.Exists($"res://Assets/Models/{model}.glb");
        MonsterTable.CheckModels(ModelExists);
        ClassTable.CheckModels(ModelExists);
    }
}
