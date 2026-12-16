using System.Diagnostics;
using GameClient.Net;
using GameClient.Ui;
using Godot;

namespace GameClient.Game;

public partial class WorldScreen
{
    // ---- 패킷 ----

    public void OnPacket(InboundPacket packet)
    {
        _hud.IncrementReceived();
        switch (packet.Id)
        {
            case PacketId.Z2CEnterZoneNotify:
                ReceiveEnterZone(packet);
                break;

            case PacketId.Z2CPlayerSnapshot:
                ReceivePlayerSnapshot(packet);
                break;

            case PacketId.Z2CMoveNotify:
                ReceiveMoves(packet);
                break;

            case PacketId.Z2CMoveCorrect:
                ReceiveMoveCorrect(packet);
                break;

            case PacketId.Z2CUnitAppear:
                ReceiveUnitAppear(packet);
                break;

            case PacketId.Z2CUnitDisappear:
                ReceiveUnitDisappear(packet);
                break;

            case PacketId.Z2CAttackNotify:
                ReceiveAttack(packet);
                break;

            case PacketId.Z2CSkillNotify:
                ReceiveSkillNotify(packet);
                break;

            case PacketId.Z2CAttackRejected:
                ReceiveAttackRejected(packet);
                break;

            case PacketId.Z2CLevelUpNotify:
                ReceiveLevelUp(packet);
                break;

            case PacketId.Z2CRespawnNotify:
                ReceiveRespawn(packet);
                break;

            case PacketId.Z2CChatNotify:
                ReceiveChat(packet);
                break;

            case PacketId.Z2CTaskResult:
                ReceiveTaskResult(packet);
                break;

            case PacketId.Z2CBotStateNotify:
                ReceiveBotState(packet);
                break;

            case PacketId.W2COfflineStart:
                ReceiveOfflineStart(packet);
                break;

            case PacketId.Z2CHpNotify:
                ReceiveHpNotify(packet);
                break;

            case PacketId.Z2CMpNotify:
                ReceiveMpNotify(packet);
                break;

            case PacketId.Z2CNpcShopBuyResult:
                ReceiveShopBuyResult(packet);
                break;

            case PacketId.Z2CNpcShopSellResult:
                ReceiveShopSellResult(packet);
                break;

            case PacketId.Z2CItemUseResult:
                ReceiveItemUseResult(packet);
                break;

            case PacketId.Z2CEcho:
                ReceiveEcho(packet);
                break;
        }
    }

    public void OnLinkClosed(string reason) => _hud.ShowDisconnected(reason);

    private void ReceiveEnterZone(InboundPacket packet)
    {
        if (Packets.TryReadEnterZone(packet.BodyBytes, out var playerId, out var zoneId))
        {
            OnEnterZone(playerId, zoneId);
        }
    }

    private void ReceivePlayerSnapshot(InboundPacket packet)
    {
        if (Packets.TryReadPlayerSnapshot(packet.BodyBytes, out var snapshotLevel, out var snapshotGold,
            out var items, out var totalMails, out var mails))
        {
            OnSnapshot(snapshotLevel, snapshotGold, items, totalMails, mails);
        }
    }

    private void ReceiveLevelUp(InboundPacket packet)
    {
        if (Packets.TryReadLevelUp(packet.BodyBytes, out var leveled, out var newLevel, out var levelHp,
            out var levelMaxHp))
        {
            OnLevelUp(leveled, newLevel, levelHp, levelMaxHp);
        }
    }

    private void ReceiveChat(InboundPacket packet)
    {
        if (Packets.TryReadChat(packet.BodyBytes, out var sender, out var text))
        {
            _chatsReceived++;
            var who = sender == _myId ? _login.Name : $"#{sender}";
            _hud.AddChatLine(who, text, sender == _myId);
        }
    }

    private void ReceiveTaskResult(InboundPacket packet)
    {
        if (Packets.TryReadTaskResult(packet.BodyBytes, out var errorCode, out var requestPacketId,
            out var tasks))
        {
            OnTaskResult(errorCode, requestPacketId, tasks);
        }
    }

    private void ReceiveBotState(InboundPacket packet)
    {
        if (Packets.Z2CBotStateNotify.TryRead(packet.BodyBytes, out var botState))
        {
            OnBotStateNotify(botState);
        }
    }

    private void ReceiveOfflineStart(InboundPacket packet)
    {
        if (Packets.W2COfflineStart.TryRead(packet.BodyBytes, out var offlineStart))
        {
            OnOfflineStartResult(offlineStart.ErrorCode);
        }
    }

    private void ReceiveHpNotify(InboundPacket packet)
    {
        if (Packets.Z2CHpNotify.TryRead(packet.BodyBytes, out var hpNotify))
        {
            OnHpNotify(hpNotify);
        }
    }

    private void ReceiveMpNotify(InboundPacket packet)
    {
        if (Packets.Z2CMpNotify.TryRead(packet.BodyBytes, out var mpNotify))
        {
            OnMpNotify(mpNotify);
        }
    }

    private void ReceiveShopBuyResult(InboundPacket packet)
    {
        if (Packets.Z2CNpcShopBuyResult.TryRead(packet.BodyBytes, out var buyResult))
        {
            OnShopBuyResult(buyResult);
        }
    }

    private void ReceiveShopSellResult(InboundPacket packet)
    {
        if (Packets.Z2CNpcShopSellResult.TryRead(packet.BodyBytes, out var sellResult))
        {
            OnShopSellResult(sellResult);
        }
    }

    private void ReceiveItemUseResult(InboundPacket packet)
    {
        if (Packets.Z2CItemUseResult.TryRead(packet.BodyBytes, out var useResult))
        {
            OnItemUseResult(useResult);
        }
    }

    private void ReceiveEcho(InboundPacket packet)
    {
        if (Packets.TryReadEcho(packet.BodyBytes, out var sentTicks))
        {
            _rttMs = (Stopwatch.GetTimestamp() - sentTicks) * SkillSpec.MsPerSecond / Stopwatch.Frequency;
        }
    }

    private void OnEnterZone(Int64 playerId, UInt32 zoneId)
    {
        if (!ZoneLayout.IsValid(zoneId))
        {
            _hud.AddSystemLine($"모르는 존 번호를 받았습니다: {zoneId}");
            return;
        }

        var previous = _zoneId;
        _myId = playerId;
        _zoneId = zoneId;
        _mpOrder.Reset(zoneId);
        // 새 존은 플레이어를 새로 만들어 반사 처치가 꺼져 있다
        _reflectUntil = 0;
        _visitedZoneIds.Add(zoneId);

        if (!_hasEntered)
        {
            // 전제: 서버는 입장 존 한가운데에 세운다(World ZoneLinkRegistry::FindEntryPoint).
            _hasEntered = true;
            (_x, _y) = ZoneLayout.CenterOf(zoneId);
            _mine = new CharacterView(_main.Models.Create(_myClass.Model, CharacterHeight),
                CharacterHeight, MyLabel(), UiKit.Accent, isMine: true);
            _actors.AddChild(_mine);
            _mine.Place(ToWorld(_x, _y));
            _mine.SetHp(_myHp, _myMaxHp);
            _hud.AddSystemLine($"존 {zoneId}에 입장했습니다 ({ZoneLayout.ProcessOf(zoneId)}).");
            _hud.Toast($"존 {zoneId}", ZoneLayout.ProcessOf(zoneId));
            Main.Log($"입장 zone={zoneId} player={playerId}");
        }
        else if (previous != zoneId)
        {
            _handoffs++;
            var isCrossProcess = ZoneLayout.ProcessOf(previous) != ZoneLayout.ProcessOf(zoneId);
            var route = isCrossProcess ? "다른 ZoneServer 프로세스로 핸드오프" : "같은 ZoneServer 안에서 이동";
            _hud.AddSystemLine($"존 {previous} → 존 {zoneId}: {route}");
            _hud.Toast($"존 {zoneId}", route);
            Main.Log($"존 이동 {previous}->{zoneId} crossProcess={isCrossProcess}");
        }

        // 전제: 입장 통지 뒤에 새 존이 둘레 전원을 출현 통지로 다시 보낸다. 여기서 지우면 경계마다 깜빡이므로
        // 표시만 하고 ViewRefreshGrace 안에 다시 오지 않은 것만 지운다.
        _unconfirmedIds.Clear();
        _unconfirmedIds.UnionWith(_others.Keys);
        _unconfirmedIds.UnionWith(_loots.Keys);
        _unconfirmedUntil = Now + ViewRefreshGrace;
        _pickupSentTimes.Clear();
        foreach (var other in _others.Values)
        {
            other.SetZone(ZoneLayout.ZoneIdOf(other.X, other.Y), _zoneId);
        }

        // 새 존은 내 좌표를 모른다: 바로 알려 그 존 사람들 화면에 내가 나타나게 한다.
        _isMoveDirty = true;
        _moveSentAt = LongAgoSeconds;
    }

    /// <summary>
    /// 서버가 적용한 태스크를 그대로 덮는다. 요청 번호 0 은 서버가 먼저 한 작업이다: 골드·아이템이면 처치 즉시 지급(Docs/farming.html).
    /// </summary>
    private void OnTaskResult(Int32 errorCode, UInt16 requestPacketId, Packets.TaskRecord[] tasks)
    {
        var isPickup = requestPacketId == (UInt16)PacketId.C2ZPickup;
        var isGranted = requestPacketId == 0;
        if (errorCode != 0)
        {
            if (isPickup)
            {
                _pickupRejectCodes[errorCode] = _pickupRejectCodes.GetValueOrDefault(errorCode) + 1;
            }

            return;
        }

        foreach (var task in tasks)
        {
            // 묶음 삭제(ItemDel)는 팔거나 먹어서 생긴다: 얻은 것이 아니다.
            if (_bag.TryApply(task, out var changed, out var isRemoved))
            {
                if (!isRemoved)
                {
                    OnItemPicked(isPickup, isGranted, changed.TemplateId);
                }

                continue;
            }

            switch (task.Kind)
            {
                case TaskKinds.CurrencyUpdate when TaskKinds.TryReadCurrencyUpdate(task, out var currency,
                    out var before)
                                                   && currency.Type == CurrencyType.Gold:
                    var gained = currency.Amount - before.Amount;
                    _gold = currency.Amount;
                    _hud.SetGold(_gold, gained);
                    if (isGranted)
                    {
                        _grantedGold++;
                    }

                    if (isPickup || isGranted)
                    {
                        _pickedGold += isPickup ? 1 : 0;
                        _hud.AddSystemLine($"골드 +{gained} (합계 {_gold})");
                        _mine?.ShowGain($"+{gained} G", LootView.ColorOf(LootView.Gold));
                        FlyIntoBag(LootView.Gold);
                    }

                    break;

                case TaskKinds.LevelUpdate when TaskKinds.TryReadLevelUpdate(task, out var level,
                    out var previousLevel):
                    OnLevelTask(level, previousLevel);
                    break;

                case TaskKinds.MailAdd when TaskKinds.TryReadMailAdd(task, out var mail, out _):
                    _mails[mail.MailId] = mail;
                    _hud.AddSystemLine($"우편이 왔습니다: {mail.Title} (우편 ID {mail.MailId})");
                    break;

                case TaskKinds.MailDel when TaskKinds.TryReadMailDel(task, out _, out var mail):
                    _mails.Remove(mail.MailId);
                    _hud.AddSystemLine(requestPacketId == 0
                        ? $"우편이 만료되어 사라졌습니다: {mail.Title} (우편 ID {mail.MailId})"
                        : $"우편을 삭제했습니다: {mail.Title} (우편 ID {mail.MailId})");
                    break;
            }
        }

        RefreshInventory();
    }

    /// <summary>존을 옮길 때마다 다시 오므로 통째로 덮는다.</summary>
    private void OnSnapshot(Packets.LevelInfo level, Int64 gold, List<Packets.ItemStack> items, Int32 totalMails,
        List<Packets.MailInfo> mails)
    {
        _myLevel = level;
        _myMaxHp = MaxHpFor(level);
        _myMaxMp = MaxMpFor(level);
        _hud.SetLevel(_myLevel, hasLeveledUp: false);
        if (_mine is not null)
        {
            _mine.DisplayName = MyLabel();
            _mine.SetHp(_myHp, _myMaxHp);
        }

        _gold = gold;
        _hud.SetGold(_gold, 0);
        _bag.Reset(items);

        _mails.Clear();
        foreach (var mail in mails)
        {
            _mails[mail.MailId] = mail;
        }

        _mailsCutAtEnter = Math.Max(0, totalMails - mails.Count);
        RefreshInventory();
        if (!_hasSnapshot)
        {
            _hasSnapshot = true;
            SendTestMails(_main.Options.SendMail);
            if (_main.Options.Open == "bag")
            {
                _hud.ToggleBag();
            }
            else if (_main.Options.Open == "mail")
            {
                _hud.ToggleMail();
            }
            else if (_main.Options.Open == "skills")
            {
                _hud.ToggleSkills();
            }
        }
        Main.Log($"입장 스냅샷 gold={gold} stacks={items.Count} mails={mails.Count}/{totalMails}");
    }

    // 서버 LevelSpec::ScaleMp 와 같은 셈이어야 한다(직업 MP 0 이면 0, 아니면 버림·1 이상). 입장·레벨 업 뒤 Z2CMpNotify 가 서버 값으로 덮는다.
    private Int32 MaxMpFor(Packets.LevelInfo level)
    {
        var levels = GameData.Levels;
        var spec = levels.Rows.TryGetValue(level.Level, out var row) ? row : levels.All[^1];
        return _myClass.MaxMp <= 0 ? 0
            : Math.Max(1, (Int32)((Int64)_myClass.MaxMp * spec.MpPct / LevelTable.HundredPercent));
    }

    // 서버 LevelSpec::ScaleHp 와 같은 셈이어야 한다(버림, 1 이상).
    private Int32 MaxHpFor(Packets.LevelInfo level)
    {
        var levels = GameData.Levels;
        var spec = levels.Rows.TryGetValue(level.Level, out var row) ? row : levels.All[^1];
        return Math.Max(1, (Int32)((Int64)_myClass.MaxHp * spec.HpPct / LevelTable.HundredPercent));
    }

    /// <summary>
    /// 숫자만 덮는다. 레벨 업 표시(최대 HP·이름표·알림)는 뒤에 오는 <see cref="PacketId.Z2CLevelUpNotify"/>가 한다:
    /// 태스크는 숫자의 정답, 통지는 둘레 표시용.
    /// </summary>
    private void OnLevelTask(Packets.LevelInfo level, Packets.LevelInfo previous)
    {
        var gained = GameData.Levels.TotalExp(level) - GameData.Levels.TotalExp(previous);
        _expGained += Math.Max(0, gained);
        _myLevel = level;
        _hud.SetLevel(_myLevel, hasLeveledUp: level.Level > previous.Level);
        if (gained > 0)
        {
            _mine?.ShowGain($"+{gained} EXP", new Color("#9fd4ff"));
        }
    }

    private void OnLevelUp(Int64 unitId, Byte level, Int32 hp, Int32 maxHp)
    {
        if (unitId == _myId)
        {
            _levelUps++;
            _myLevel = _myLevel with { Level = level };
            (_myHp, _myMaxHp) = (hp, maxHp);
            _mine!.DisplayName = MyLabel();
            _mine.SetHp(_myHp, _myMaxHp);
            _mine.ShowGain($"LEVEL UP!  Lv {level}", UiKit.Accent);
            _hud.SetLevel(_myLevel, hasLeveledUp: true);
            _hud.Toast("레벨 업!", $"Lv {level}  ·  최대 HP {maxHp}");
            _hud.AddSystemLine($"레벨이 올랐습니다: Lv {level} (최대 HP {maxHp})");
            Main.Log($"레벨 업 level={level} maxHp={maxHp}");
            return;
        }

        if (_others.TryGetValue(unitId, out var other))
        {
            other.SetLevel(level);
            other.SetHp(hp, maxHp);
            if (other.Kind == UnitKind.Player && !_isTouring)
            {
                _hud.AddSystemLine($"#{unitId % ShortIdModulo} 이(가) Lv {level} 이 되었습니다");
            }
        }
    }
}
