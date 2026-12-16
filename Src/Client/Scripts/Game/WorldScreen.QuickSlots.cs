using GameClient.Net;
using Godot;

namespace GameClient.Game;

// 퀵슬롯 1~0: 키로 쓰고, 기술 창(K)·가방에서 끌어다 바꾼다. 배치는 캐릭터마다 user:// 파일(서버 저장 없음).
public partial class WorldScreen
{
    // 덮개 높이를 이만큼 계단으로 끊는다: 매 프레임 칸을 다시 그리지 않게
    private const float CoverSteps = 60f;
    private const double TenthsPerSecond = 10.0;

    private QuickSlotLayout _quickSlots = null!;
    private readonly QuickSlotState[] _quickSlotStates = new QuickSlotState[QuickSlotLayout.Count];

    private string QuickSlotPath => ProjectSettings.GlobalizePath($"user://quickslots/{_login.PlayerId}.txt");

    private void LoadQuickSlots()
    {
        var data = GameData.Instance;
        _quickSlots = QuickSlotLayout.Load(QuickSlotPath, IsQuickSlotAllowed)
            ?? QuickSlotLayout.Default(_myClass.QuickSkills, Shop.PotionFor(data, isMpPotion: false),
                Shop.PotionFor(data, isMpPotion: true));
        _hud.SetQuickSlots(_quickSlots);
    }

    // 직업 퀵슬롯 기술과 물약만 놓는다(기본 공격은 좌클릭).
    private bool IsQuickSlotAllowed(QuickSlot slot) => slot.Kind switch
    {
        QuickSlotKind.Skill => _myClass.QuickSkills.Any(skill => skill.Id == slot.Id),
        QuickSlotKind.Item => GameData.Instance.ItemTable.Find(slot.Id) is { } item && Shop.IsPotion(item),
        _ => true,
    };

    public void PlaceQuickSlot(Int32 index, QuickSlot slot)
    {
        if (IsQuickSlotAllowed(slot))
        {
            _quickSlots.Place(index, slot);
            SaveQuickSlots();
        }
    }

    public void SwapQuickSlots(Int32 first, Int32 second)
    {
        _quickSlots.Swap(first, second);
        SaveQuickSlots();
    }

    public void ClearQuickSlot(Int32 index)
    {
        _quickSlots.Clear(index);
        SaveQuickSlots();
    }

    private void SaveQuickSlots()
    {
        _hud.SetQuickSlots(_quickSlots);
        try
        {
            _quickSlots.Save(QuickSlotPath);
        }
        catch (IOException exception)
        {
            // 저장을 못 해도 이번 접속 동안은 바꾼 배치로 쓴다
            Main.Log($"퀵슬롯 저장 실패 {exception.Message}");
        }
    }

    private void UseQuickSlot(Int32 index)
    {
        var slot = _quickSlots[index];
        switch (slot.Kind)
        {
            case QuickSlotKind.Skill:
                UseQuickSkill((Byte)slot.Id);
                break;
            case QuickSlotKind.Item:
                UseQuickItem(slot.Id);
                break;
            default:
                _hud.AddSystemLine(
                    $"퀵슬롯 {QuickSlotLayout.KeyName(index)}은(는) 빈 칸입니다. K 기술 창에서 기술을 끌어다 놓으세요.");
                break;
        }
    }

    private void RefreshQuickSlots()
    {
        for (var index = 0; index < QuickSlotLayout.Count; index++)
        {
            _quickSlotStates[index] = QuickSlotStateOf(_quickSlots[index]);
        }

        _hud.UpdateQuickSlots(_quickSlotStates);
    }

    private QuickSlotState QuickSlotStateOf(QuickSlot slot)
    {
        if (slot.Kind == QuickSlotKind.Item)
        {
            var count = _bag.CountOf(slot.Id);
            return new QuickSlotState(0f, 0, count == 0, count);
        }

        var index = slot.Kind == QuickSlotKind.Skill ? SkillIndexOf((Byte)slot.Id) : -1;
        if (index < 0)
        {
            return new QuickSlotState(0f, 0, false, QuickSlotState.NoCount);
        }

        var skill = _mySkills[index];
        var left = Math.Max(0, _skillReadyTimes[index] - Now);
        var ratio = skill.Cooldown > 0 ? (float)Math.Min(1, left / skill.Cooldown) : 0f;
        var isShortOfMp = _myMaxMp > 0 && skill.MpCost > _myMp;
        return new QuickSlotState(MathF.Ceiling(ratio * CoverSteps) / CoverSteps,
            (Int32)Math.Ceiling(left * TenthsPerSecond), isShortOfMp, QuickSlotState.NoCount);
    }
}
