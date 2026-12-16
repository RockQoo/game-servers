using GameClient.Net;
using GameClient.Ui;
using Godot;

namespace GameClient.Game;

/// <summary>기술 창(K): 직업 퀵슬롯 기술 목록. 줄을 끌어 아래 퀵슬롯 칸에 놓는다(기본 공격은 좌클릭이라 칸에 두지 않는다).</summary>
public partial class Hud
{
    private const Int32 SkillWindowWidth = 620;
    private const Int32 SkillRowSeparation = 4;
    private const Int32 SkillRowHeight = 34;
    private const Int32 SkillNameWidth = 110;

    private PanelContainer _skillWindow = null!;
    private Label _skillBasic = null!;
    private VBoxContainer _skillRows = null!;

    public bool IsSkillWindowOpen => _skillWindow.Visible;

    private void BuildSkillWindow(Control root)
    {
        _skillWindow = UiKit.Panel(root, Control.LayoutPreset.Center, Vector2.Zero, new Vector2(SkillWindowWidth, 0));
        _skillWindow.Visible = false;
        var box = UiKit.VBox(_skillWindow, 10);
        UiKit.Label(box, "기술", WindowTitleFontSize, UiKit.Accent);
        _skillBasic = UiKit.Label(box, string.Empty, UiKit.TextFontSize);
        _skillBasic.AutowrapMode = TextServer.AutowrapMode.WordSmart;
        _skillRows = UiKit.VBox(box, SkillRowSeparation);
        var hint = UiKit.Label(box,
            "줄을 끌어 아래 퀵슬롯 칸에 놓기  ·  칸끼리 끌면 바꾸기  ·  칸을 밖으로 끌면 비우기  ·  " +
            "가방의 물약도 끌어 놓을 수 있습니다  ·  K 또는 Esc로 닫기", UiKit.HintFontSize, UiKit.Muted);
        hint.AutowrapMode = TextServer.AutowrapMode.WordSmart;
    }

    public void ToggleSkills()
    {
        _skillWindow.Visible = !_skillWindow.Visible;
        if (_skillWindow.Visible)
        {
            _bagWindow.Visible = false;
            _mailWindow.Visible = false;
        }
    }

    /// <summary>직업은 접속 동안 바뀌지 않아 한 번만 채운다.</summary>
    public void SetSkills(ClassSpec spec)
    {
        var chain = string.Join(" → ", spec.BasicSkills.Select(skill => skill.Name));
        _skillBasic.Text = spec.BasicSkills.Count > 1
            ? $"좌클릭 기본 공격: {chain} (동작이 끝날 때 다시 누르면 다음 단계)"
            : $"좌클릭 기본 공격: {chain}";
        foreach (var skill in spec.QuickSkills)
        {
            AddSkillRow(skill);
        }

        if (spec.QuickSkills.Count == 0)
        {
            UiKit.Label(_skillRows, $"{spec.Name}은(는) 퀵슬롯 기술이 없습니다.", UiKit.TextFontSize, UiKit.Muted);
        }
    }

    private void AddSkillRow(SkillSpec skill)
    {
        var row = Slot($"{skill.Describe()}\n끌어서 퀵슬롯 칸에 놓기");
        row.CustomMinimumSize = new Vector2(0, SkillRowHeight);
        row.MouseDefaultCursorShape = Control.CursorShape.Drag;
        _skillRows.AddChild(row);
        var line = UiKit.HBox(row, QuickSlotSeparation);
        line.MouseFilter = Control.MouseFilterEnum.Ignore;
        var name = UiKit.Label(line, skill.Name, UiKit.TextFontSize, UiKit.Accent);
        name.CustomMinimumSize = new Vector2(SkillNameWidth, 0);
        // Describe() 는 "이름(모양, 쿨다운 피해)" 이라 이름은 앞 칸에 두고 괄호 안만
        var shape = skill.Describe()[(skill.Name.Length + 1)..^1];
        var detail = UiKit.Label(line, $"{shape}  ·  MP {skill.MpCost}", UiKit.SmallFontSize, UiKit.Muted);
        detail.VerticalAlignment = VerticalAlignment.Center;
        name.VerticalAlignment = VerticalAlignment.Center;
        var data = QuickSlot.Skill(skill.Id).Encode();
        row.SetDragForwarding(Callable.From((Vector2 _) => DragOut(row, skill.Name, data)),
            Callable.From((Vector2 _, Variant _) => false), Callable.From((Vector2 _, Variant _) => { }));
    }

    // 기술 줄·가방 물약 칸에서 끌기 시작: 놓을 곳은 퀵슬롯 칸뿐이다.
    private static Variant DragOut(Control source, string name, string data)
    {
        source.SetDragPreview(DragPreview(name));
        return data;
    }
}
