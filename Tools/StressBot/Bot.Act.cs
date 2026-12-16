using System.Diagnostics;
using GameClient.Net;

namespace StressBot;

/// <summary>봇의 행동(걷기·모드별 목표·공격·줍기). RunAsync 가 틱마다 Act 를 부른다.</summary>
public sealed partial class Bot
{
    private void Act()
    {
        var now = Now;
        if (_hp <= 0)
        {
            // 쓰러진 동안은 서버가 이동을 받지 않는다(STALL 로 세지 않게)
            _movingSince = -1;
            return;
        }

        switch (options.Mode)
        {
            case "gather":
                ActGather(now);
                return;
            case "handoff":
                ActHandoff(now);
                return;
        }

        if (_cast.IsCasting(now))
        {
            // STALL 로 세지 않게(시전 중엔 서 있다)
            _movingSince = -1;
            TryPickup(now);
            return;
        }

        if (now < _lungeMoveWaitUntil)
        {
            // 돌진 Move 통지를 기다리며 서 있는다(때리기·줍기는 한다)
            _movingSince = -1;
            TryAttack(now);
            TryPickup(now);
            return;
        }

        var (goalX, goalY, stopAt) = ChooseGoal();
        if (Chase.Step(_x, _y, goalX, goalY, stopAt, _class.MoveSpeed * (float)TickSeconds) is { } next)
        {
            _x = Math.Clamp(next.X, WorldEdgeInset, ZoneLayout.WorldMaxX - WorldEdgeInset);
            _y = Math.Clamp(next.Y, WorldEdgeInset, ZoneLayout.WorldMaxY - WorldEdgeInset);
            Send(PacketId.C2ZMove, Packets.Move(_x, _y));
            TrackMove();
            Interlocked.Increment(ref Stats.MovesSent);
            _lastMoveSentAt = now;
            _lastStepAt = now;
            if (_movingSince < 0)
            {
                _movingSince = now;
            }
        }
        else
        {
            _movingSince = -1;
            if (now - _lastMoveSentAt > 1.0)
            {
                // 서 있어도 가끔 좌표를 다시 알린다(클라이언트의 하트비트와 같다).
                Send(PacketId.C2ZMove, Packets.Move(_x, _y));
                _lastMoveSentAt = now;
            }
        }

        TryAttack(now);
        TryPickup(now);

        if (options.IsChatEnabled && now >= _nextChatAt)
        {
            _nextChatAt = now + ChatIntervalMinSeconds + _random.NextDouble() * ChatIntervalJitterSeconds;
            Send(PacketId.C2ZChat, Packets.Chat($"{name} 부하 테스트 중"));
            Interlocked.Increment(ref Stats.Chats);
        }
    }

    private const double GatherChatSeconds = 2.0;
    private const double GatherMoveSeconds = 1.0;
    private const float GatherRadius = 5f;
    private const float HandoffMargin = 3f;

    /// <summary>handoff 에서 모두가 같은 때에 방향을 바꾸도록 실행 전체가 같이 본다.</summary>
    public static readonly Stopwatch RunClock = Stopwatch.StartNew();

    // 도착했으면 false.
    private bool TryStepToward(float goalX, float goalY, double now)
    {
        if (Chase.Step(_x, _y, goalX, goalY, 0f, _class.MoveSpeed * (float)TickSeconds) is not { } next)
        {
            return false;
        }

        _x = Math.Clamp(next.X, WorldEdgeInset, ZoneLayout.WorldMaxX - WorldEdgeInset);
        _y = Math.Clamp(next.Y, WorldEdgeInset, ZoneLayout.WorldMaxY - WorldEdgeInset);
        SendMove(now);
        return true;
    }

    private void SendMove(double now)
    {
        Send(PacketId.C2ZMove, Packets.Move(_x, _y));
        TrackMove();
        Interlocked.Increment(ref Stats.MovesSent);
        _lastMoveSentAt = now;
        _lastStepAt = now;
        if (_movingSince < 0)
        {
            _movingSince = now;
        }
    }

    // 채팅은 존 전체라 모두가 받는다 -- 받는 봇이 지연을 잰다.
    private void ActGather(double now)
    {
        var (gx, gy) = options.GatherAt;
        var isFar = MathF.Sqrt(((_x - gx) * (_x - gx)) + ((_y - gy) * (_y - gy))) > GatherRadius;
        if (!isFar && !_hasArrived)
        {
            Volatile.Write(ref _hasArrived, true);
        }

        if (isFar)
        {
            TryStepToward(gx, gy, now);
        }
        else if (now - _lastMoveSentAt >= GatherMoveSeconds)
        {
            var angle = _random.NextDouble() * Math.PI * 2;
            var radius = _random.NextDouble() * GatherRadius;
            _x = gx + (float)(Math.Cos(angle) * radius);
            _y = gy + (float)(Math.Sin(angle) * radius);
            SendMove(now);
        }
        else
        {
            _movingSince = -1;
        }

        if (now >= _nextChatAt)
        {
            _nextChatAt = now + GatherChatSeconds;
            Send(PacketId.C2ZChat, Packets.Chat(LatencyStamp.Make(Stopwatch.GetTimestamp())));
            Interlocked.Increment(ref Stats.Chats);
        }
    }

    /// <summary>CenterY = 첫 존 세로 가운데.</summary>
    public static (UInt32 West, UInt32 East, float BoundaryX, float CenterY) HandoffBoundary()
    {
        var west = ZoneLayout.Ids[0];
        var (cx, cy) = ZoneLayout.CenterOf(west);
        var boundaryX = ZoneLayout.MinXOf(west) + ZoneLayout.ZoneSize;
        return (west, ZoneLayout.ZoneIdOf(boundaryX + 1, cy), boundaryX, cy);
    }

    private void ActHandoff(double now)
    {
        var lostBefore = _handoff.Lost;
        _handoff.TryExpire(Stopwatch.GetTimestamp());
        var (_, _, boundaryX, centerY) = HandoffBoundary();
        var isEastSide = (Int64)(RunClock.Elapsed.TotalSeconds / options.HandoffEvery) % 2 == 1;
        var goalX = boundaryX + (isEastSide ? HandoffMargin : -HandoffMargin);
        var goalY = centerY + ((index * HandoffSpreadStep) % HandoffSpreadCount) - HandoffSpreadHalf;
        var before = ZoneLayout.ZoneIdOf(_x, _y);
        if (!TryStepToward(goalX, goalY, now))
        {
            if (!_hasArrived)
            {
                Volatile.Write(ref _hasArrived, true);
            }

            _movingSince = -1;
            if (now - _lastMoveSentAt > 1.0)
            {
                SendMove(now);
                _movingSince = -1;
            }
        }
        else if (ZoneLayout.ZoneIdOf(_x, _y) != before && ZoneLayout.ZoneIdOf(_x, _y) != _zoneId)
        {
            // 표 = 들어갈 존(입장 통지의 존과 짝짓는다).
            _handoff.Start(Stopwatch.GetTimestamp(), ZoneLayout.ZoneIdOf(_x, _y));
        }

        if (_handoff.Lost != lostBefore && Stats.IsMeasuring)
        {
            Interlocked.Add(ref Stats.HandoffsLost, _handoff.Lost - lostBefore);
        }
    }

    private (float X, float Y, float StopAt) ChooseGoal()
    {
        // 가는 길의 몬스터를 쫓으면 그 자리에 바로 다시 서는 몬스터(학살 숲)에 묶여 --home-zone 에 닿지 못한다.
        if (ShouldWaitForHomeZone && !_hasArrived)
        {
            if (MathF.Abs(_targetX - _x) + MathF.Abs(_targetY - _y) < 2f)
            {
                PickWanderTarget();
            }

            return (_targetX, _targetY, 0f);
        }

        if (Nearest(UnitKind.Loot, LootDetourRange) is { } loot)
        {
            return (loot.X, loot.Y, LootStopDistance);
        }

        if (Nearest(UnitKind.Monster, MonsterChaseRange) is { } monster)
        {
            return (monster.X, monster.Y, Chase.StopDistance(_class.BasicAttack.Range));
        }

        if (MathF.Abs(_targetX - _x) + MathF.Abs(_targetY - _y) < 2f)
        {
            PickWanderTarget();
        }

        return (_targetX, _targetY, 0f);
    }

    private void PickWanderTarget()
    {
        // 대부분은 지금 존(--home-zone 이면 그 존) 안에서, 가끔은 월드 아무 곳(존 이동·핸드오프가 일어난다).
        // --home-zone 은 그 존에 처음 들어갈 때까지 곧장 간다: 도중에 월드 아무 곳을 고르면 준비(전원 도착)가 늦어진다.
        var isHeadingHome = ShouldWaitForHomeZone && !_hasArrived;
        if (!isHeadingHome && _random.NextDouble() < options.CrossZoneChance)
        {
            _targetX = (float)(_random.NextDouble() * ZoneLayout.WorldMaxX);
            _targetY = (float)(_random.NextDouble() * ZoneLayout.WorldMaxY);
        }
        else
        {
            var zone = options.HomeZone != 0 ? options.HomeZone : ZoneLayout.IsValid(_zoneId) ? _zoneId
                : ZoneLayout.ZoneIdOf(_x, _y);
            _targetX = ZoneLayout.MinXOf(zone) + WanderZoneMargin
                + (float)(_random.NextDouble() * (ZoneLayout.ZoneSize - 2 * WanderZoneMargin));
            _targetY = ZoneLayout.MinYOf(zone) + WanderZoneMargin
                + (float)(_random.NextDouble() * (ZoneLayout.ZoneSize - 2 * WanderZoneMargin));
        }
    }

    private (Int64 Id, float X, float Y, float Distance)? Nearest(UnitKind kind, float within,
        bool shouldIncludeOtherZones = false)
    {
        (Int64, float, float, float)? best = null;
        var bestDistance = within;
        foreach (var (unitId, unit) in _units)
        {
            if (unit.Kind != kind
                || (kind == UnitKind.Monster
                    && (unit.Hp <= 0 || IgnoredMonsterTemplates.Contains((Int32)unit.Variant))))
            {
                continue;
            }

            // 경계 너머 몬스터는 쫓지 않는다(따라가면 존을 넘는다). 때리기는 한다(서버가 고스트로 판정해 경계 타격으로 넘긴다).
            if (kind == UnitKind.Monster && !shouldIncludeOtherZones && ZoneLayout.ZoneIdOf(unit.X, unit.Y) != _zoneId)
            {
                continue;
            }

            var distance = MathF.Sqrt(((unit.X - _x) * (unit.X - _x)) + ((unit.Y - _y) * (unit.Y - _y)));
            if (distance < bestDistance)
            {
                bestDistance = distance;
                best = (unitId, unit.X, unit.Y, distance);
            }
        }

        return best;
    }

    private void TryAttack(double now)
    {
        var canUseQuick = options.Skills != "basic";
        if (canUseQuick && TryReflect(now))
        {
            return;
        }

        if (_cast.IsCasting(now)
            || Nearest(UnitKind.Monster, SkillTable.MaxReach, shouldIncludeOtherZones: true) is not { } target)
        {
            return;
        }

        // 시전 기술은 서 있을 때만 -- 막 멈춘 직후엔 마지막 이동 요청이 다음 서버 틱에 들어가 시전이 취소된다.
        var isWalking = _movingSince >= 0 || now - _lastStepAt < StandStillBeforeCast;
        var index = SkillPicker.Pick(_class.Skills, _class.BasicSkills.Count, _skillReadyTimes, now, target.Distance,
            -AimRangeMargin, _mp, isStanding: !isWalking, _basicsSinceQuick,
            canUseQuick);
        if (index < 0)
        {
            return;
        }

        var skill = _class.Skills[index];
        _basicsSinceQuick = index < _class.BasicSkills.Count ? _basicsSinceQuick + 1 : 0;
        _skillReadyTimes[index] = AttackCooldown.OnSent(now, skill.Cooldown);
        _cast.OnSent(skill, now);
        if (skill.IsLunge)
        {
            _lungeMoveWaitUntil = now + LungeMoveWaitSeconds;
            _lungeSkill = skill.Id;
        }

        // 서버 MP 통지가 오기 전 다음 판단이 같은 MP 를 두 번 쓰지 않게
        _mp -= skill.MpCost;
        // 한 대상 기술만 대상을 싣는다. 범위 기술은 대상 0 + 대상 쪽 방향이다(클라이언트와 같다): 대상을 실으면 서버가 사거리를 다시 재
        // 봇이 본 위치가 늦은 만큼 OutOfRange 로 거절한다.
        Send(PacketId.C2ZAttack, Packets.Attack(skill.Shape == SkillShape.Single ? target.Id : 0, skill.Id,
            Packets.AimToward(_x, _y, target.X, target.Y)));
        Interlocked.Increment(ref Stats.Attacks);
        Stats.Count(Stats.SkillSendCounts, (Int32)skill.Id);
    }

    // 반사 처치는 대상이 없어 몬스터가 ReflectNear 안에 있을 때만 켠다(몰이 부하용이라 기술 고르기와 따로 먼저 본다).
    private bool TryReflect(double now)
    {
        for (var index = 0; index < _class.Skills.Count; index++)
        {
            var skill = _class.Skills[index];
            if (skill.Effect != SkillEffect.ReflectKill || skill.MpCost > _mp
                || !SelfSkillCooldown.CanSend(_cast.IsCasting(now), now, _skillReadyTimes[index])
                || Nearest(UnitKind.Monster, ReflectNear) is null)
            {
                continue;
            }

            _skillReadyTimes[index] = _selfSkill.OnSent(skill.Id, index, _skillReadyTimes[index], now, skill.Cooldown);
            // 자기 효과는 방향을 쓰지 않지만 서버는 늘 길이 1 을 본다
            Send(PacketId.C2ZAttack, Packets.Attack(0, skill.Id, new Packets.Direction(1f, 0f)));
            Interlocked.Increment(ref Stats.Attacks);
            Stats.Count(Stats.SkillSendCounts, (Int32)skill.Id);
            // ReflectsUsed 는 여기가 아니라 EffectStart 에서 센다
            return true;
        }

        return false;
    }

    private void TryPickup(double now)
    {
        const float reach = Pickup.Range - 0.5f;
        foreach (var (unitId, unit) in _units)
        {
            if (unit.Kind != UnitKind.Loot)
            {
                continue;
            }

            var dx = unit.X - _x;
            var dy = unit.Y - _y;
            if ((dx * dx) + (dy * dy) > reach * reach
                || now - _pickupSentTimes.GetValueOrDefault(unitId, PickupNeverSentAt) < PickupResendSeconds)
            {
                continue;
            }

            _pickupSentTimes[unitId] = now;
            _pendingPickupTimes.Enqueue(now);
            Send(PacketId.C2ZPickup, Packets.Pickup(unitId));
            Interlocked.Increment(ref Stats.PickupsSent);
        }
    }
}
