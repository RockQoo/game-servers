using System.Diagnostics;
using GameClient.Net;

namespace StressBot;

/// <summary>봇이 받은 패킷을 상태에 반영한다(Drain 이 패킷 종류마다 부른다).</summary>
public sealed partial class Bot
{
    private void ReceiveLogin(InboundPacket packet)
    {
        if (Packets.TryReadLoginResult(packet.BodyBytes, out var loginError, out _, out _,
            out var loginClass,
            out var loginLevel) && loginError == 0)
        {
            Interlocked.Increment(ref Stats.LoggedIn);
            Class = loginClass;
            Level = loginLevel;
            _class = Classes.FirstOrDefault(spec => spec.Id == loginClass) is { Name.Length: > 0 } known
                ? known : _wanted;
            _hp = _class.MaxHp;
            _mp = _class.MaxMp;
            Stats.Count(Stats.Classes, loginClass.ToString());
        }
        else if (!_loginRetry.TryScheduleRetry(loginError, Now))
        {
            Stats.Count(Stats.CloseReasons, $"login error {loginError}");
            _hasLoginFailed = true;
        }
    }

    private void ReceiveEnterZone(InboundPacket packet)
    {
        if (Packets.TryReadEnterZone(packet.BodyBytes, out var playerId, out var zoneId))
        {
            // 들어갈 존과 같은 입장 통지만 이 넘기의 응답이다(앞 넘기의 늦은 통지는 PendingLatency 가 버린다).
            if (HasEntered && zoneId != _zoneId
                && _handoff.Complete(packet.ReceivedAt, zoneId) is { } handoffMs && Stats.IsMeasuring)
            {
                Stats.HandoffLatency.Add(handoffMs);
            }

            OnEnterZone(playerId, zoneId);
        }
    }

    private void ReceiveMoves(InboundPacket packet)
    {
        if (Packets.TryReadMoves(packet.BodyBytes, out var moves))
        {
            foreach (var move in moves)
            {
                if (move.UnitId == _myId)
                {
                    _lastSelfConfirmAt = Now;
                    MatchMoveAck(move.Position.X, move.Position.Y, packet.ReceivedAt);
                }
                else if (_units.TryGetValue(move.UnitId, out var unit))
                {
                    unit.X = move.Position.X;
                    unit.Y = move.Position.Y;
                }
            }
        }
    }

    private void ReceiveMoveCorrect(InboundPacket packet)
    {
        if (_moveCorrection.OnCorrect(packet.BodyBytes, Send) is { } corrected)
        {
            // 보간 없이 그 자리로(그 좌표는 OnCorrect 가 이미 보냈다): 다음 걸음은 서버가 받아들인 좌표에서 잰다.
            (_x, _y) = (corrected.X, corrected.Y);
            _lastMoveSentAt = Now;
            _moveAcks.Clear();
            Interlocked.Increment(ref Stats.MoveCorrected);
            Stats.Count(Stats.MoveCorrectReasons, corrected.Reason.ToString());
        }
    }

    private void ReceiveUnitAppear(InboundPacket packet)
    {
        if (Packets.TryReadUnitAppear(packet.BodyBytes, out var appearedUnits))
        {
            foreach (var info in appearedUnits.Where(info => info.UnitId != _myId))
            {
                if (info.Kind == UnitKind.Loot && !_units.ContainsKey(info.UnitId))
                {
                    Interlocked.Increment(ref Stats.LootsSeen);
                }

                _units[info.UnitId] =
                    new Unit(info.Kind, info.Variant, info.Position.X, info.Position.Y, info.Hp);
            }
        }
    }

    private void ReceiveUnitDisappear(InboundPacket packet)
    {
        if (Packets.TryReadUnitDisappear(packet.BodyBytes, out var goneUnitIds))
        {
            foreach (var unitId in goneUnitIds)
            {
                _units.Remove(unitId);
                _pickupSentTimes.Remove(unitId);
            }
        }
    }

    private void ReceiveChat(InboundPacket packet)
    {
        if (Packets.TryReadChat(packet.BodyBytes, out var chatSender, out var chatText)
            && chatSender != _myId
            && LatencyStamp.TryRead(chatText, out var chatSentAt))
        {
            Interlocked.Increment(ref Stats.StampedChatsIn);
            // 준비 중 몫을 섞지 않는다
            if (Stats.IsInMeasureWindow(chatSentAt))
            {
                Stats.ChatLatency.Add(LatencyStamp.ElapsedMs(chatSentAt, packet.ReceivedAt));
            }
        }
    }

    private void ReceiveSkillNotify(InboundPacket packet)
    {
        Interlocked.Increment(ref Stats.SkillNotifies);
        if (Packets.Z2CSkillNotify.TryRead(packet.BodyBytes, out var notify))
        {
            OnSkillNotify(notify);
        }
    }

    private void ReceiveAttackNotify(InboundPacket packet)
    {
        Interlocked.Increment(ref Stats.AttackNotifies);
        if (Packets.Z2CAttackNotify.TryRead(packet.BodyBytes, out var attack))
        {
            var (attacker, target, targetHp) = (attack.Attacker, attack.Target, attack.TargetHp);
            if (attacker != _myId)
            {
                CountWarned(attacker, target, attack.Skill);
            }

            if (attacker == _myId)
            {
                Interlocked.Increment(ref Stats.Hits);
                Stats.Count(Stats.SkillHitCounts, (Int32)attack.Skill);
                if (targetHp == 0)
                {
                    Interlocked.Increment(ref Stats.Kills);
                    if (_class.Skills.Any(skill => skill.IsSelf && skill.Id == attack.Skill))
                    {
                        Interlocked.Increment(ref Stats.ReflectKills);
                    }
                }
            }

            if (target == _myId)
            {
                // 옛 존 피격은 새 존 입장 HP 보다 늦게 닿을 수 있다(Z2CHpNotify 와 같은 거르기). 거른 통지는 쓰러짐 집계에도 쓰지 않는다.
                if (OwnHpFilter.ShouldAccept(attack.ZoneId, _zoneId))
                {
                    if (attack.KnockTo != attack.TargetAt)
                    {
                        // 서버가 나를 밀었다: 그 좌표를 되보낼 때까지 서버는 내 이동을 버린다(EMoveReject.Knocked).
                        (_x, _y) = (attack.KnockTo.X, attack.KnockTo.Y);
                        Send(PacketId.C2ZMove, Packets.Move(_x, _y));
                        _lastMoveSentAt = Now;
                        _moveAcks.Clear();
                        Interlocked.Increment(ref Stats.KnockedSelf);
                    }

                    _hp = targetHp;
                    if (targetHp == 0)
                    {
                        Interlocked.Increment(ref Stats.Deaths);
                    }
                }
            }
            else if (_units.TryGetValue(target, out var hurt))
            {
                hurt.Hp = targetHp;
            }
        }
    }

    private void ReceiveAttackRejected(InboundPacket packet)
    {
        // 미리 막아 둔 시전 기술이 거절되면 CastStart 가 오지 않는다 -- 서서 기다리지 않게 푼다.
        if (Packets.TryReadAttackRejected(packet.BodyBytes, out _, out var refusedSkill,
            out var refusedReason))
        {
            // Cooldown 거절은 서버 문제가 아니라 지연 차이다(보낸 시각 기준 쿨다운) -- 따로 센다.
            Interlocked.Increment(ref refusedReason == SelfSkillCooldown.RejectCooldown
                    ? ref Stats.AttackCooldownRejected : ref Stats.AttackRejected);
            Stats.Count(Stats.AttackRejectCounts, ((AttackReject)refusedReason).ToString());
            _cast.OnRejected(refusedSkill);
            if (refusedSkill == _lungeSkill)
            {
                // 거절된 돌진은 서버가 옮기지 않았다
                _lungeMoveWaitUntil = 0;
            }

            if (_selfSkill.OnRejected(refusedSkill, refusedReason, Now) is { } restore)
            {
                _skillReadyTimes[restore.Slot] = restore.ReadyAt;
            }
            else if (AttackCooldown.OnRejected(_class.Skills, _skillReadyTimes, refusedSkill, refusedReason,
                Now) is { } retry)
            {
                _skillReadyTimes[retry.Slot] = retry.ReadyAt;
            }
        }
    }

    private void ReceiveMpNotify(InboundPacket packet)
    {
        if (Packets.Z2CMpNotify.TryRead(packet.BodyBytes, out var mpNotify)
            && _mpOrder.TryAccept(mpNotify.ZoneId, mpNotify.Seq))
        {
            _mp = mpNotify.Mp;
        }
    }

    private void ReceiveHpNotify(InboundPacket packet)
    {
        if (Packets.Z2CHpNotify.TryRead(packet.BodyBytes, out var hpNotify))
        {
            if (hpNotify.UnitId == _myId)
            {
                if (OwnHpFilter.ShouldAccept(hpNotify.ZoneId, _zoneId))
                {
                    _hp = hpNotify.Hp;
                }
            }
            else if (_units.TryGetValue(hpNotify.UnitId, out var healed))
            {
                healed.Hp = hpNotify.Hp;
            }
        }
    }

    private void ReceiveLevelUp(InboundPacket packet)
    {
        if (Packets.TryReadLevelUp(packet.BodyBytes, out var leveled, out _, out var levelHp, out _)
            && leveled == _myId)
        {
            _hp = levelHp;
            Interlocked.Increment(ref Stats.LevelUps);
        }
    }

    private void ReceiveRespawn(InboundPacket packet)
    {
        if (Packets.TryReadRespawn(packet.BodyBytes, out var revived, out var rx, out var ry, out var rhp))
        {
            if (revived == _myId)
            {
                // 쓰러지기 직전 보낸 이동은 서버가 지웠을 수 있다: 서버는 다음 걸음을 이 좌표에서 잰다.
                (_x, _y, _hp) = (rx, ry, rhp);
            }
            else if (_units.TryGetValue(revived, out var unit))
            {
                (unit.X, unit.Y, unit.Hp) = (rx, ry, rhp);
            }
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

    private void OnEnterZone(Int64 playerId, UInt32 zoneId)
    {
        _mpOrder.Reset(zoneId);
        if (!HasEntered)
        {
            HasEntered = true;
            Interlocked.Increment(ref Stats.Entered);
            (_x, _y) = ZoneLayout.CenterOf(zoneId);
            PickWanderTarget();
        }
        else if (zoneId != _zoneId)
        {
            Interlocked.Increment(ref Stats.Handoffs);
        }

        if (!_hasArrived && BotReadiness.IsArrivalOnEnter(options.Mode, options.HomeZone, enteredZone: zoneId))
        {
            Volatile.Write(ref _hasArrived, true);
        }

        _myId = playerId;
        _zoneId = zoneId;
        _units.Clear();
        _pickupSentTimes.Clear();
        _moveAcks.Clear();
        // _pendingPickupTimes 는 비우지 않는다: 떠난 존에 보낸 줍기도 결과가 온다(거절로). 비우면 그 결과가 새 존의 줍기와 짝지어진다.
        _lastSelfConfirmAt = Now;
        Send(PacketId.C2ZMove, Packets.Move(_x, _y));
    }

    private void OnTaskResult(Int32 errorCode, UInt16 requestPacketId, Packets.TaskRecord[] tasks)
    {
        // 요청 번호 0 = 서버가 먼저 한 작업(처치 즉시 지급 등). DB 에 들어간 값이라 줍기처럼 덮되(check-db 대조) 줍기 지연 짝에는 넣지 않는다.
        if (requestPacketId == 0)
        {
            if (errorCode == 0)
            {
                ApplyGains(tasks, isGranted: true);
            }

            return;
        }

        if (requestPacketId != (UInt16)PacketId.C2ZPickup)
        {
            return;
        }

        // 순서대로 짝짓는다: 같은 봇의 줍기는 한 레인에서 순서대로 처리되고 요청마다 결과가 하나 온다.
        // _pickupSentTimes 로 짝짓지 않는다 -- 룻이 사라지면 지워지고 다시 보내면 덮인다.
        while (_pendingPickupTimes.TryPeek(out var stale) && Now - stale > PickupLostSeconds)
        {
            _pendingPickupTimes.Dequeue();
            Interlocked.Increment(ref Stats.PickupsLost);
        }

        if (_pendingPickupTimes.TryDequeue(out var sentAt) && Stats.IsMeasuring)
        {
            Stats.AddPickupLatency(TimeSpan.FromSeconds(Now - sentAt));
        }

        if (errorCode != 0)
        {
            Stats.Count(Stats.PickupRejectCodes, errorCode);
            return;
        }

        ApplyGains(tasks, isGranted: false);
    }

    private void TrackMove() => _moveAcks.Track(_x, _y, Stopwatch.GetTimestamp());

    private void MatchMoveAck(float x, float y, Int64 receivedAt)
    {
        if (!_moveAcks.TryMatch(x, y, out var sentAt) || !Stats.IsSentInMeasureWindow(sentAt))
        {
            return;
        }

        if (Stats.IsMeasuring)
        {
            Stats.MoveAckLatency.Add(LatencyStamp.ElapsedMs(sentAt, receivedAt));
        }
        else
        {
            Interlocked.Increment(ref Stats.MoveAcksUnacked);
        }
    }

    private static void CountDroppedMove(Int64 sentAt, MoveAckDrop reason)
    {
        if (!Stats.IsSentInMeasureWindow(sentAt))
        {
            return;
        }

        if (!Stats.IsMeasuring)
        {
            Interlocked.Increment(ref Stats.MoveAcksUnacked);
            return;
        }

        switch (reason)
        {
            case MoveAckDrop.Merged:
                Interlocked.Increment(ref Stats.MoveAcksMerged);
                break;
            case MoveAckDrop.Cleared:
                Interlocked.Increment(ref Stats.MoveAcksCleared);
                break;
            default:
                Interlocked.Increment(ref Stats.MoveAcksExpired);
                break;
        }
    }

    private void ApplyGains(Packets.TaskRecord[] tasks, bool isGranted)
    {
        foreach (var task in tasks)
        {
            if (_bag.TryApply(task, out var stack, out var isRemoved))
            {
                Items[stack.TemplateId] = _bag.CountOf(stack.TemplateId);
                if (!isRemoved)
                {
                    Interlocked.Increment(ref isGranted ? ref Stats.GrantedItems : ref Stats.PickedItems);
                }

                continue;
            }

            switch (task.Kind)
            {
                case TaskKinds.CurrencyUpdate when TaskKinds.TryReadCurrencyUpdate(task, out var currency, out _)
                                                   && currency.Type == CurrencyType.Gold:
                    Gold = currency.Amount;
                    Interlocked.Increment(ref isGranted ? ref Stats.GrantedGold : ref Stats.PickedGold);
                    break;
                case TaskKinds.LevelUpdate when TaskKinds.TryReadLevelUpdate(task, out var level, out _):
                    // 절대값(DB 에 쓴 값) -- 더하지 않고 덮는다
                    Level = level;
                    Interlocked.Increment(ref Stats.ExpGrants);
                    break;
            }
        }
    }

    private void OnSkillNotify(Packets.Z2CSkillNotify notify)
    {
        if (notify.Caster == _myId)
        {
            OnMySkillNotify(notify);
            return;
        }

        _warnings.OnNotify(notify.Caster, notify.Skill, notify.Target, notify.Phase, notify.DurationMs, Now);
    }

    private void OnMySkillNotify(Packets.Z2CSkillNotify notify)
    {
        if (notify.Phase == SkillPhase.CastStart)
        {
            _cast.OnCastStart(notify.DurationMs, GameData.Instance.Get<SkillSpec>(notify.Skill)?.LastHitMs ?? 0, Now);
        }
        else if (notify.Phase == SkillPhase.CastCancel)
        {
            _cast.OnCastCancel();
            Interlocked.Increment(ref Stats.CastsCanceled);
        }
        else if (notify.Phase == SkillPhase.EffectStart && _selfSkill.OnEffectStart(notify.Skill, Now) is { } confirmed)
        {
            // 쿨다운은 받은 시각부터(서버보다 먼저 끝나지 않게)
            _skillReadyTimes[confirmed.Slot] = confirmed.ReadyAt;
            Interlocked.Increment(ref Stats.ReflectsUsed);
        }
        else if (notify.Phase == SkillPhase.Swing && GameData.Instance.Get<SkillSpec>(notify.Skill) is { } swung)
        {
            _cast.OnSwing(swung, Now);
        }
        else if (notify.Phase == SkillPhase.Move)
        {
            OnMyMoveNotify(notify);
        }
    }

    // 돌진·점멸: 넉백처럼 서버가 옮긴 자리를 되보낼 때까지 서버는 내 이동을 버린다.
    private void OnMyMoveNotify(Packets.Z2CSkillNotify notify)
    {
        _lungeMoveWaitUntil = 0;
        (_x, _y) = (notify.AimAt.X, notify.AimAt.Y);
        Send(PacketId.C2ZMove, Packets.Move(_x, _y));
        _lastMoveSentAt = Now;
        _moveAcks.Clear();
    }

    // 예고를 먼저 받았으면 그만큼 미리 본 것이다(화면 동기 측정).
    private void CountWarned(Int64 attacker, Int64 target, Byte skill)
    {
        Interlocked.Increment(ref Stats.OthersAttacks);
        if (_warnings.OnResult(attacker, skill, target, Now) is { } lead)
        {
            Interlocked.Increment(ref Stats.WarnedAttacks);
            Interlocked.Add(ref Stats.LeadSumMs, (Int64)(lead * MsPerSecond));
        }
    }
}
