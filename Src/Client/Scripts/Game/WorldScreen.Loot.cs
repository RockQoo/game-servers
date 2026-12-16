using GameClient.Net;
using Godot;

namespace GameClient.Game;

public partial class WorldScreen
{
    private void RefreshInventory()
    {
        var stacks = _bag.Ordered().ToList();
        _hud.SetBag(stacks);
        _hud.SetShopState(_gold, stacks);
        _hud.SetMails([.. _mails.Values.OrderByDescending(mail => mail.MailId)], _mailsCutAtEnter);
    }

    private void FlyIntoBag(UInt16 type)
    {
        if (_mine is null)
        {
            return;
        }

        var head = _mine.GlobalPosition + new Vector3(0, CharacterHeight, 0);
        if (!_camera.IsPositionBehind(head))
        {
            _hud.FlyIntoBag(_camera.UnprojectPosition(head), type);
        }
    }

    /// <summary>확인용(<c>--send-mail=N</c>): 결과는 MailAdd 태스크로 돌아와 우편함에 들어간다.</summary>
    private void SendTestMails(Int32 count)
    {
        if (_main.Link is not { IsConnected: true } link)
        {
            return;
        }

        for (var index = 1; index <= count; index++)
        {
            var title = $"테스트 우편 {index} ({DateTime.Now:HH:mm:ss})";
            link.Send(PacketId.C2ZMailAdd,
                Packets.MailAdd(title, $"{_login.Name}에게 보낸 {index}번째 테스트 우편입니다.\n본문 줄바꿈과 한글이 그대로 오는지 확인합니다.",
                SecondsPerHour * index));
            _hud.IncrementSent();
        }
    }

    public void DeleteMail(Int64 mailId)
    {
        if (mailId != 0 && _main.Link is { IsConnected: true } link)
        {
            link.Send(PacketId.C2ZMailDel, Packets.MailDel(mailId));
            _hud.IncrementSent();
        }
    }

    private void OnItemPicked(bool isPickup, bool isGranted, UInt16 type)
    {
        if (!isPickup && !isGranted)
        {
            return;
        }

        _pickedItems += isPickup ? 1 : 0;
        _grantedItems += isGranted ? 1 : 0;
        var total = _bag.CountOf(type);
        _hud.AddSystemLine($"{LootView.NameOf(type)} 획득 (이번 접속 {total}개)");
        _mine?.ShowGain($"+{LootView.NameOf(type)}", LootView.ColorOf(type).Lightened(GainColorLighten));
        FlyIntoBag(type);
    }

    /// <summary>한 명만 받는지는 서버가 정한다: 거절되면 결과로 오고, 주워지면 사라짐 통지가 온다.</summary>
    private void TryPickupNearby(double now)
    {
        if (_myHp <= 0 || _main.Link is not { IsConnected: true } link)
        {
            return;
        }

        // 조금 안쪽에서만 보낸다: 내 좌표가 서버에 닿기 전이면 거리 밖으로 거절된다.
        const float reach = Pickup.Range - 0.5f;
        foreach (var (lootId, loot) in _loots)
        {
            var dx = loot.X - _x;
            var dy = loot.Y - _y;
            if ((dx * dx) + (dy * dy) > reach * reach
                || now - _pickupSentTimes.GetValueOrDefault(lootId, LongAgoSeconds) < PickupRetryInterval)
            {
                continue;
            }

            _pickupSentTimes[lootId] = now;
            link.Send(PacketId.C2ZPickup, Packets.Pickup(lootId));
            _hud.IncrementSent();
            _pickupsSent++;
        }
    }

    private (float X, float Y)? NearestLoot()
    {
        (float X, float Y)? best = null;
        var bestDistance = LootDetourRange * LootDetourRange;
        foreach (var loot in _loots.Values)
        {
            var distance = ((loot.X - _x) * (loot.X - _x)) + ((loot.Y - _y) * (loot.Y - _y));
            if (distance < bestDistance)
            {
                bestDistance = distance;
                best = (loot.X, loot.Y);
            }
        }

        return best;
    }
}
