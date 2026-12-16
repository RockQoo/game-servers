using GameClient.Net;

namespace GameClient.Game;

public enum QuickSlotKind : Byte
{
    Empty,
    Skill,
    Item,
}

/// <summary>퀵슬롯 칸 하나: 기술(skills.csv id) 또는 소모품(items.csv id).</summary>
public readonly record struct QuickSlot(QuickSlotKind Kind, UInt16 Id)
{
    private const string SkillPrefix = "skill:";
    private const string ItemPrefix = "item:";
    private const string EmptyText = "-";

    public static readonly QuickSlot Empty = new(QuickSlotKind.Empty, 0);

    public bool IsEmpty => Kind == QuickSlotKind.Empty;

    public static QuickSlot Skill(Byte id) => new(QuickSlotKind.Skill, id);

    public static QuickSlot Item(UInt16 id) => new(QuickSlotKind.Item, id);

    /// <summary>파일 한 칸·끌기 자료("skill:12", "item:4", 빈 칸 "-").</summary>
    public string Encode() => Kind switch
    {
        QuickSlotKind.Skill => $"{SkillPrefix}{Id}",
        QuickSlotKind.Item => $"{ItemPrefix}{Id}",
        _ => EmptyText,
    };

    /// <summary>모르는 글이면 null.</summary>
    public static QuickSlot? Decode(string text)
    {
        if (text == EmptyText)
        {
            return Empty;
        }

        if (text.StartsWith(SkillPrefix, StringComparison.Ordinal)
            && Byte.TryParse(text.AsSpan(SkillPrefix.Length), out var skill))
        {
            return Skill(skill);
        }

        return text.StartsWith(ItemPrefix, StringComparison.Ordinal)
            && UInt16.TryParse(text.AsSpan(ItemPrefix.Length), out var item)
            ? Item(item)
            : null;
    }
}

/// <summary>
/// 칸 그림에 쓰는 지금 상태. CoverRatio = 쿨다운 덮개 높이(1 = 막 씀, 0 = 다 참), TenthsLeft = 남은 0.1초 수,
/// IsDim = MP 가 모자라거나 물약이 없음, Count = 물약 개수(기술은 <see cref="NoCount"/>).
/// </summary>
public readonly record struct QuickSlotState(float CoverRatio, Int32 TenthsLeft, bool IsDim, Int32 Count)
{
    public const Int32 NoCount = -1;
}

/// <summary>
/// 화면 아래 퀵슬롯 1~0. 배치는 캐릭터마다 클라이언트 파일에 두고 서버에는 저장하지 않는다(서버는 직업 기술인지만 본다).
/// 같은 기술·물약은 한 칸에만 둔다: 다른 칸에 놓으면 앞 칸은 빈다.
/// </summary>
public sealed class QuickSlotLayout
{
    public const Int32 Count = 10;

    // 기본 배치에서 물약이 가는 칸(키 5·6). 나머지 칸은 기술 창 순서대로 채운다.
    private const Int32 HpPotionSlot = 4;
    private const Int32 MpPotionSlot = 5;
    private const char Separator = ',';

    private readonly QuickSlot[] _slots = new QuickSlot[Count];

    public QuickSlot this[Int32 index] => _slots[index];

    public static QuickSlotLayout Default(IReadOnlyList<SkillSpec> quickSkills, UInt16? hpPotion, UInt16? mpPotion)
    {
        var layout = new QuickSlotLayout();
        layout._slots[HpPotionSlot] = hpPotion is { } hp ? QuickSlot.Item(hp) : QuickSlot.Empty;
        layout._slots[MpPotionSlot] = mpPotion is { } mp ? QuickSlot.Item(mp) : QuickSlot.Empty;
        var skillSlots = Enumerable.Range(0, Count).Where(index => index is not (HpPotionSlot or MpPotionSlot));
        foreach (var (slot, skill) in skillSlots.Zip(quickSkills))
        {
            layout._slots[slot] = QuickSlot.Skill(skill.Id);
        }

        return layout;
    }

    /// <summary>파일이 없거나 칸 수가 다르거나 모르는 칸이 있으면 null. 직업에 없는 기술·물약이 아닌 것은 빈 칸으로 읽는다.</summary>
    public static QuickSlotLayout? Load(string path, Func<QuickSlot, bool> isAllowed)
    {
        if (!File.Exists(path))
        {
            return null;
        }

        var parts = File.ReadAllText(path).Trim().Split(Separator);
        if (parts.Length != Count)
        {
            return null;
        }

        var layout = new QuickSlotLayout();
        for (var index = 0; index < Count; index++)
        {
            if (QuickSlot.Decode(parts[index]) is not { } slot)
            {
                return null;
            }

            layout._slots[index] = isAllowed(slot) ? slot : QuickSlot.Empty;
        }

        return layout;
    }

    public void Save(string path)
    {
        Directory.CreateDirectory(Path.GetDirectoryName(path)!);
        File.WriteAllText(path, string.Join(Separator, _slots.Select(slot => slot.Encode())));
    }

    public void Place(Int32 index, QuickSlot slot)
    {
        for (var other = 0; other < Count; other++)
        {
            if (!slot.IsEmpty && _slots[other] == slot)
            {
                _slots[other] = QuickSlot.Empty;
            }
        }

        _slots[index] = slot;
    }

    public void Swap(Int32 first, Int32 second) => (_slots[first], _slots[second]) = (_slots[second], _slots[first]);

    public void Clear(Int32 index) => _slots[index] = QuickSlot.Empty;

    /// <summary>키 1~9 = 칸 0~8, 키 0 = 칸 9.</summary>
    public static string KeyName(Int32 index) => index == Count - 1 ? "0" : $"{index + 1}";
}
