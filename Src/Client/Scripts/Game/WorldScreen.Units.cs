using GameClient.Net;
using GameClient.Ui;
using Godot;

namespace GameClient.Game;

public partial class WorldScreen
{
    private void ReceiveMoves(InboundPacket packet)
    {
        if (Packets.TryReadMoves(packet.BodyBytes, out var moves))
        {
            foreach (var move in moves)
            {
                OnMoveNotify(move.UnitId, move.Position.X, move.Position.Y);
            }
        }
    }

    private void ReceiveMoveCorrect(InboundPacket packet)
    {
        if (_moveCorrection.OnCorrect(packet.BodyBytes, SendCorrectedMove) is { } corrected)
        {
            OnMoveCorrect(corrected.X, corrected.Y);
        }
    }

    private void ReceiveUnitAppear(InboundPacket packet)
    {
        if (Packets.TryReadUnitAppear(packet.BodyBytes, out var units))
        {
            foreach (var unit in units)
            {
                OnUnitAppear(unit);
            }
        }
    }

    private void ReceiveUnitDisappear(InboundPacket packet)
    {
        if (Packets.TryReadUnitDisappear(packet.BodyBytes, out var goneUnitIds))
        {
            foreach (var unitId in goneUnitIds)
            {
                OnUnitDisappear(unitId);
            }
        }
    }

    private void ReceiveRespawn(InboundPacket packet)
    {
        if (Packets.TryReadRespawn(packet.BodyBytes, out var revived, out var rx, out var ry, out var hp))
        {
            OnRespawn(revived, rx, ry, hp);
        }
    }

    private void OnMoveNotify(Int64 mover, float x, float y)
    {
        if (mover == _myId)
        {
            (_serverX, _serverY) = (x, y);
            return;
        }

        // 모르는 유닛의 이동은 버린다: 누가 보이는지는 출현·사라짐 통지가 정한다.
        if (_others.TryGetValue(mover, out var other))
        {
            other.X = x;
            other.Y = y;
            other.View.MoveTo(ToWorld(x, y));
            other.SetZone(ZoneLayout.ZoneIdOf(x, y), _zoneId);
        }
    }

    // 송신 간격을 기다리지 않는다: 기다리는 동안 걸은 거리만큼 보정 좌표에서 멀어져 서버가 보정 기다림을 끝내지 않는다.
    private void SendCorrectedMove(PacketId id, Byte[] bodyBytes)
    {
        if (_main.Link is { IsConnected: true } link)
        {
            link.Send(id, bodyBytes);
            _hud.IncrementSent();
        }
    }

    // 서버가 내 이동을 거절했다: 서버가 받아들인 마지막 요청 좌표로 바로 옮긴다(보간 없음). 그 좌표는 SendCorrectedMove 가 이미 보냈다.
    private void OnMoveCorrect(float x, float y)
    {
        (_x, _y) = (x, y);
        (_serverX, _serverY) = (x, y);
        _mine?.Place(ToWorld(x, y));
        _isMoveDirty = false;
        _moveSentAt = Now;
        _hud.AddSystemLine($"서버가 이동을 되돌렸습니다 ({x:F1}, {y:F1}).");
    }

    private void OnUnitAppear(Packets.UnitInfo unit)
    {
        if (unit.UnitId == _myId)
        {
            return;
        }

        _unconfirmedIds.Remove(unit.UnitId);

        if (unit.Kind == UnitKind.Loot)
        {
            if (!_loots.ContainsKey(unit.UnitId))
            {
                var type = (UInt16)unit.Variant;
                var view = new LootView(type);
                _actors.AddChild(view);
                view.Position = ToWorld(unit.Position.X, unit.Position.Y);
                _loots[unit.UnitId] = (view, unit.Position.X, unit.Position.Y, type);
                _lootsSeen++;
            }

            return;
        }

        if (!_others.TryGetValue(unit.UnitId, out var other))
        {
            var isMonster = unit.Kind == UnitKind.Monster;
            var look = GameData.Instance.Get<MonsterLook>(unit.Variant) ?? MonsterLook.Unknown(unit.Variant);
            var height = isMonster ? look.Height : CharacterHeight;
            // 플레이어의 variant 는 직업 id. 모르는 직업이면 유닛 id 로 모델을 고른다.
            var playerClass = isMonster ? null : ClassOf(unit.Variant);
            var model = isMonster ? look.Model : playerClass?.Model ?? ModelLibrary.CharacterFor(unit.UnitId);
            Color? personal = isMonster ? null : ModelLibrary.ColorFor(unit.UnitId);
            var view = new CharacterView(_main.Models.Create(model, height), height, string.Empty,
                personal ?? UiKit.Danger, isMine: false, ringColor: personal);
            _actors.AddChild(view);
            view.Place(ToWorld(unit.Position.X, unit.Position.Y));
            other = new Remote(view, unit.Kind,
                isMonster ? look.Name : $"#{unit.UnitId % ShortIdModulo}{ClassTag(playerClass)}", _nameplates);
            _others[unit.UnitId] = other;

            if (isMonster ? _seenMonsterIds.Add(unit.UnitId) : _seenOtherIds.Add(unit.UnitId))
            {
                Main.Log($"{(isMonster ? "몬스터" : "다른 플레이어")} 발견 unit={unit.UnitId} zone={_zoneId}");
            }
        }

        other.X = unit.Position.X;
        other.Y = unit.Position.Y;
        other.View.MoveTo(ToWorld(unit.Position.X, unit.Position.Y));
        // 몬스터는 0 = 표시 안 함
        other.SetLevel(unit.Level);
        other.SetBot(unit.BotKind, unit.BotState);
        NoteBotSeen(unit.UnitId, unit.BotKind);
        other.SetHp(unit.Hp, unit.MaxHp);

        var unitZone = ZoneLayout.ZoneIdOf(unit.Position.X, unit.Position.Y);
        other.SetZone(unitZone, _zoneId);
        if (unitZone != _zoneId && _seenGhostIds.Add(unit.UnitId))
        {
            Main.Log($"경계 너머 유닛 발견 unit={unit.UnitId} zone={unitZone} myZone={_zoneId}");
        }
    }

    private void OnUnitDisappear(Int64 unitId)
    {
        _unconfirmedIds.Remove(unitId);
        if (_others.Remove(unitId, out var other))
        {
            other.View.QueueFree();
        }

        if (_loots.Remove(unitId, out var loot))
        {
            // 누가 주웠는지는 통지에 없다: 줍는 거리 안의 가장 가까운 플레이어로 짐작하고, 없으면 시간이 지난 것으로 본다.
            if (TakerOf(loot.X, loot.Y) is { } taker)
            {
                loot.View.FlyTo(taker, CharacterHeight * LootFlyHeightRatio);
            }
            else
            {
                loot.View.Vanish();
            }

            _pickupSentTimes.Remove(unitId);
        }
    }

    private CharacterView? TakerOf(float x, float y)
    {
        var reach = Pickup.Range + 1f;
        var bestDistance = reach * reach;
        CharacterView? best = null;
        if (_mine is not null && _myHp > 0)
        {
            var distance = ((x - _x) * (x - _x)) + ((y - _y) * (y - _y));
            if (distance <= bestDistance)
            {
                (best, bestDistance) = (_mine, distance);
            }
        }

        foreach (var other in _others.Values)
        {
            if (other.Kind != UnitKind.Player)
            {
                continue;
            }

            var distance = ((x - other.X) * (x - other.X)) + ((y - other.Y) * (y - other.Y));
            if (distance < bestDistance)
            {
                (best, bestDistance) = (other.View, distance);
            }
        }

        return best;
    }

    private void OnRespawn(Int64 unitId, float x, float y, Int32 hp)
    {
        if (unitId == _myId)
        {
            // 쓰러지기 직전 보낸 이동은 서버가 지웠을 수 있다: 서버는 다음 이동을 이 좌표에서 잰다.
            (_x, _y) = (x, y);
            (_serverX, _serverY) = (x, y);
            _mine?.Place(ToWorld(x, y));
            _myHp = hp;
            _mine!.DisplayName = MyLabel();
            _mine.SetHp(_myHp, _myMaxHp);
            return;
        }

        if (_others.TryGetValue(unitId, out var other))
        {
            other.X = x;
            other.Y = y;
            other.View.Place(ToWorld(x, y));
            other.SetHp(hp, other.MaxHp);
        }
    }

    private sealed class Remote(CharacterView view, UnitKind kind, string name, NameplateSettings nameplates)
    {
        private readonly NameplateSettings _nameplates = nameplates;

        public CharacterView View { get; } = view;
        public UnitKind Kind { get; } = kind;
        public string Name { get; } = name;
        public BotKind BotKind { get; private set; }
        public BotState BotState { get; private set; }
        public float X { get; set; }
        public float Y { get; set; }
        public Int32 Hp { get; private set; }
        public Int32 MaxHp { get; private set; }

        /// <summary>내 존과 다르면 옆 존이 넘겨 준 고스트다.</summary>
        public UInt32 Zone { get; private set; }

        private string _zoneTag = string.Empty;
        private string _levelTag = string.Empty;

        public void SetLevel(Byte level) => _levelTag = LevelTag(level);

        /// <summary>머리 위 이름표 위 줄에 "[오프라인] 사냥 중"을 단다. 바뀌면 이름표를 다시 쓴다.</summary>
        public void SetBot(BotKind kind, BotState state)
        {
            if ((kind, state) == (BotKind, BotState))
            {
                return;
            }

            (BotKind, BotState) = (kind, state);
            SetHp(Hp, MaxHp);
        }

        public void SetHp(Int32 hp, Int32 maxHp)
        {
            (Hp, MaxHp) = (hp, maxHp);
            var mode = _nameplates.For(Kind);
            View.DisplayName = mode == NameplateMode.All ? FullLabel(hp, maxHp) : $"{_zoneTag}{Name}";
            View.ShowOverhead(NameplateSettings.IsNameShown(mode), NameplateSettings.IsBarShown(mode));
            View.SetFade(hp > 0 ? 1f : DeadFade);
            View.SetHp(hp, maxHp);
        }

        public void RefreshNameplate() => SetHp(Hp, MaxHp);

        /// <summary>값만 바꾸고 화면은 나중에(<see cref="RefreshNameplate"/>) 그린다: 맞는 순간까지 HP 막대를 남긴다.</summary>
        public void StoreHp(Int32 hp, Int32 maxHp) => (Hp, MaxHp) = (hp, maxHp);

        private string FullLabel(Int32 hp, Int32 maxHp)
        {
            var botLine = BotDisplay.HeadLine(BotKind, BotState);
            var top = botLine.Length > 0 ? $"{botLine}\n" : string.Empty;
            return hp > 0 ? $"{top}{_zoneTag}{Name}{_levelTag}  HP {hp}/{maxHp}"
                : $"{top}{_zoneTag}{Name}{_levelTag}  (쓰러짐)";
        }

        public void SetZone(UInt32 zone, UInt32 myZone)
        {
            Zone = zone;
            var tag = zone == myZone ? string.Empty : $"[존 {zone}] ";
            if (tag != _zoneTag)
            {
                _zoneTag = tag;
                SetHp(Hp, MaxHp);
            }
        }
    }
}
