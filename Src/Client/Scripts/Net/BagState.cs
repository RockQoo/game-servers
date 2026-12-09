using System.Collections.Generic;
using System.Linq;

namespace GameClient.Net;

/// <summary>
/// 내 가방(묶음 itemId -> 종류·개수). 서버가 보낸 태스크를 그대로 적용한다: 묶음 추가·개수 변경은 "이 묶음은 이제 이 개수"라 덮고,
/// 묶음 삭제(ItemDel, 다 팔거나 다 먹음)는 지운다. 클라이언트 화면과 StressBot 이 같이 쓴다(Godot 을 모른다).
/// </summary>
public sealed class BagState
{
    private readonly Dictionary<long, (ushort Type, int Count)> stacks_ = [];

    public int StackCount => stacks_.Count;

    /// <summary>입장 스냅샷은 존을 옮길 때마다 다시 와서 통째로 덮는다.</summary>
    public void Reset(IEnumerable<Packets.ItemStack> items)
    {
        stacks_.Clear();
        foreach (var stack in items)
        {
            stacks_[stack.ItemId] = (stack.TemplateId, stack.Count);
        }
    }

    /// <summary>가방 태스크면 적용하고 true. <paramref name="stack"/> 은 바뀐 묶음(지웠으면 지운 묶음의 마지막 모습)이다.</summary>
    public bool TryApply(Packets.TaskRecord task, out Packets.ItemStack stack, out bool removed)
    {
        removed = false;
        switch (task.Kind)
        {
            case TaskKinds.ItemAdd when TaskKinds.TryReadItemAdd(task, out stack, out _):
            case TaskKinds.ItemCount when TaskKinds.TryReadItemCount(task, out stack, out _):
                stacks_[stack.ItemId] = (stack.TemplateId, stack.Count);
                return true;
            case TaskKinds.ItemDel when TaskKinds.TryReadItemDel(task, out _, out stack):
                stacks_.Remove(stack.ItemId);
                removed = true;
                return true;
            default:
                stack = Packets.ItemStack.Empty;
                return false;
        }
    }

    public int CountOf(ushort type) => stacks_.Values.Where(stack => stack.Type == type).Sum(stack => stack.Count);

    public int StacksOf(ushort type) => stacks_.Values.Count(stack => stack.Type == type);

    public Packets.ItemStack? Find(long itemId) =>
        stacks_.TryGetValue(itemId, out var value) ? new Packets.ItemStack(itemId, value.Type, value.Count) : null;

    /// <summary>그 종류의 첫 묶음(만든 순서 = itemId 순). 물약 단축키가 먹을 묶음을 고른다.</summary>
    public Packets.ItemStack? FirstOf(ushort type) => Ordered().Where(stack => stack.TemplateId == type).Select(stack => (Packets.ItemStack?)stack).FirstOrDefault();

    /// <summary>가방 칸 순서(만든 순서 = itemId 순, 서버 입장 패킷과 같다).</summary>
    public IEnumerable<Packets.ItemStack> Ordered() =>
        stacks_.OrderBy(pair => pair.Key).Select(pair => new Packets.ItemStack(pair.Key, pair.Value.Type, pair.Value.Count));

    /// <summary>요약 줄의 bag=종류:개수/묶음수.</summary>
    public string Describe() =>
        string.Join(",", stacks_.Values.GroupBy(stack => stack.Type).Select(group => $"{group.Key}:{group.Sum(stack => stack.Count)}/{group.Count()}"));
}
