using GameClient.Net;
using Godot;

namespace GameClient.Game;

public partial class WorldScreen
{
    private void ReceiveAttack(InboundPacket packet)
    {
        if (Packets.Z2CAttackNotify.TryRead(packet.BodyBytes, out var attack))
        {
            OnAttack(attack.Attacker, attack.Target, attack.Damage, attack.TargetHp, attack.Skill,
                ((attack.AttackerAt.X, attack.AttackerAt.Y), (attack.TargetAt.X, attack.TargetAt.Y)),
                attack.ZoneId);
            if (attack.KnockTo != attack.TargetAt)
            {
                OnKnockBack(attack.Target, attack.KnockTo.X, attack.KnockTo.Y);
            }
        }
    }

    private void ReceiveSkillNotify(InboundPacket packet)
    {
        if (Packets.Z2CSkillNotify.TryRead(packet.BodyBytes, out var skillNotify))
        {
            OnSkillNotify(skillNotify);
        }
    }

    private void ReceiveAttackRejected(InboundPacket packet)
    {
        if (Packets.TryReadAttackRejected(packet.BodyBytes, out var refused, out var refusedSkill,
            out var reason))
        {
            _rejectCounts[reason] = _rejectCounts.GetValueOrDefault(reason) + 1;
            // 미리 막아 둔 시전 기술이 거절되면 CastStart 가 오지 않는다.
            _cast.OnRejected(refusedSkill);
            if (_prediction.TryRollBack(refusedSkill))
            {
                _mine?.CancelAttack();
            }

            if (_selfSkill.OnRejected(refusedSkill, reason, Now) is { } restore)
            {
                // 서버가 쓰지 않은 쿨다운을 되돌린다(Cooldown 이면 잠시 뒤 다시)
                _skillReadyTimes[restore.Slot] = restore.ReadyAt;
            }
            else if (AttackCooldown.OnRejected(_myClass.Skills, _skillReadyTimes, refusedSkill, reason,
                Now) is { } retry)
            {
                // Cooldown 거절은 지연 차이라 잠시 뒤 다시
                _skillReadyTimes[retry.Slot] = retry.ReadyAt;
            }

            if (ViewOf(refused) is { } refusedView)
            {
                _combat.ShowRejected(_mine!.Position, refusedView.Position);
            }

            if (!_isTouring)
            {
                _hud.AddSystemLine($"서버가 공격을 거절했습니다: {RejectName(reason)}");
            }
        }
    }

    private void OnSkillNotify(Packets.Z2CSkillNotify notify)
    {
        _skillNotifies++;
        var spec = GameData.Instance.Get<SkillSpec>(notify.Skill);
        var isMine = notify.Caster == _myId;
        switch (notify.Phase)
        {
            case SkillPhase.CastStart:
                if (spec is { } cast)
                {
                    _skillEffects.ShowCast(notify.Caster, cast, (notify.CasterAt.X, notify.CasterAt.Y),
                        (notify.AimAt.X, notify.AimAt.Y), notify.DurationMs / SkillSpec.MsPerSecond);
                }

                if (isMine)
                {
                    _cast.OnCastStart(notify.DurationMs, Now);
                    if (!_isTouring && !_main.Options.IsFightEnabled)
                    {
                        _hud.AddSystemLine(
                            $"{spec?.Name ?? $"기술 {notify.Skill}"} 시전 중 " +
                            $"({notify.DurationMs / SkillSpec.MsPerSecond:0.0#}초, 움직이면 취소)");
                    }
                }

                break;

            case SkillPhase.CastCancel:
                _skillEffects.CancelCast(notify.Caster);
                _warnings.OnNotify(notify.Caster, notify.Skill, notify.Target, notify.Phase, notify.DurationMs, Now);
                if (isMine)
                {
                    _cast.OnCastCancel();
                    _myCastsCanceled++;
                    if (!_isTouring && !_main.Options.IsFightEnabled)
                    {
                        _hud.AddSystemLine($"{spec?.Name ?? $"기술 {notify.Skill}"} 시전이 취소되었습니다.");
                    }
                }

                return;

            case SkillPhase.Launch:
                // 투사체는 쏘는 순간 동작을 튼다(맞았다는 통지는 닿은 뒤에 온다). 내 것은 보낼 때 이미 틀었다.
                if (!isMine)
                {
                    ViewOf(notify.Caster)?.PlayAttack(spec?.Clip ?? string.Empty, spec?.HitMs ?? 0);
                }

                var from = ViewOf(notify.Caster)?.Position ?? ToWorld(notify.CasterAt.X, notify.CasterAt.Y);
                var target = notify.Target;
                _skillEffects.ShowProjectile(from, ToWorld(notify.AimAt.X, notify.AimAt.Y),
                    () => ViewOf(target)?.Position, notify.DurationMs / SkillSpec.MsPerSecond);
                break;

            case SkillPhase.EffectStart:
                // 예고·투사체가 없어 화면 동기 측정에서 뺀다(return).
                if (isMine)
                {
                    if (_selfSkill.OnEffectStart(notify.Skill, Now) is { } confirmed)
                    {
                        // 쿨다운은 받은 시각부터: 서버보다 먼저 끝나지 않게
                        _skillReadyTimes[confirmed.Slot] = confirmed.ReadyAt;
                    }

                    _reflectUntil = Now + (notify.DurationMs / SkillSpec.MsPerSecond);
                    _hud.AddSystemLine(
                        $"{spec?.Name ?? $"기술 {notify.Skill}"} 켜짐 " +
                        $"({notify.DurationMs / SkillSpec.MsPerSecond:0.#}초 동안 나를 때린 몬스터는 바로 쓰러집니다)");
                    RefreshReflectLabel();
                }

                return;
        }

        if (!isMine)
        {
            _warnings.OnNotify(notify.Caster, notify.Skill, notify.Target, notify.Phase, notify.DurationMs, Now);
        }
    }

    // 서버는 이미 그 자리로 옮겼다(뒤따르는 이동 알림도 같은 자리). 걸어가지 않고 빠르게 미끄러지게만 그린다.
    private void OnKnockBack(Int64 target, float x, float y)
    {
        if (target == _myId)
        {
            // 서버는 이 좌표를 되보낼 때까지 그 전에 보낸 내 이동을 버린다(EMoveReject.Knocked). 바로 되보낸다.
            (_x, _y) = (x, y);
            (_serverX, _serverY) = (x, y);
            SendCorrectedMove(PacketId.C2ZMove, Packets.Move(x, y));
            _isMoveDirty = false;
            _moveSentAt = Now;
            _dodgeLockUntil = Math.Max(_dodgeLockUntil, Now + KnockDodgeLockSeconds);
            _knockedMe++;
        }

        if (ViewOf(target) is { } view)
        {
            view.KnockTo(ToWorld(x, y));
            _knockbacks++;
        }
    }

    private void OnAttack(Int64 attacker, Int64 target, Int32 damage, Int32 targetHp, Byte skill,
                          ((float X, float Y) From, (float X, float Y) To)? server, UInt32 notifyZoneId)
    {
        if (attacker != _myId)
        {
            _othersAttacks++;
            if (_warnings.OnResult(attacker, skill, target, Now) is { } lead)
            {
                _warnedAttacks++;
                _leadSumMs += lead * MsPerSecond;
            }
        }

        var attackerView = ViewOf(attacker);
        var targetView = ViewOf(target);
        var skillSpec = GameData.Instance.Get<SkillSpec>(skill);
        var isConfirmed = attacker == _myId && _prediction.TryConfirm(skill, Now);
        var isProjectile = skillSpec?.IsProjectile ?? false;
        var hitDelay = 0.0;
        if (attackerView is not null)
        {
            if (targetView is not null)
            {
                attackerView.FaceTowards(targetView.Position);
            }

            if (!isProjectile && !isConfirmed)
            {
                attackerView.PlayAttack(skillSpec?.Clip ?? string.Empty, skillSpec?.HitMs ?? 0);
            }

            // 맞은 쪽 반응은 칼·손이 닿는 순간에. 투사체는 이미 닿은 뒤라 늦추지 않는다.
            hitDelay = isProjectile ? 0.0 : attackerView.SecondsUntilAttackHit();
        }

        if (target == _myId && damage == 0 && Now < _dodgeInvulnUntil + DodgedHitGraceSeconds && Now >= _reflectUntil)
        {
            _dodgedHits++;
        }

        _combat.ShowAttack(attackerView?.Position, targetView?.Position, server, skillSpec?.IsProjectile ?? false);

        if (attacker == _myId)
        {
            OnMyAttackResult(target, damage, targetHp, skillSpec, server);
        }
        // 옛 존 피격은 새 존 입장 HP 보다 늦게 닿을 수 있다(OnHpNotify 와 같은 거르기). 거른 통지는 HUD 줄·쓰러짐 집계에도 쓰지 않는다.
        var isMine = target == _myId;
        var isOwnAccepted = isMine && OwnHpFilter.ShouldAccept(notifyZoneId, _zoneId);
        // 반사로 막은 타격(0)은 처치 줄이 따로 나온다
        if (attacker != _myId && isOwnAccepted && !(damage == 0 && Now < _reflectUntil))
        {
            _hud.AddSystemLine($"{damage} 피해를 받았습니다 (HP {targetHp})");
        }

        if (isOwnAccepted)
        {
            _myHp = targetHp;
            _mine!.DisplayName = MyLabel();

            if (targetHp == 0)
            {
                _deaths++;
                _hud.AddSystemLine("쓰러졌습니다. 잠시 뒤 그 자리에서 일어납니다.");
            }
        }
        else if (!isMine && _others.TryGetValue(target, out var other))
        {
            other.StoreHp(targetHp, other.MaxHp);
        }

        // 반사 처치(자기 기술)는 몰이 사냥에서 한꺼번에 많이 나서 불꽃·멈춤 없이 숫자만 띄운다. 0 피해(막음)도 같다.
        var hit = new HitReaction(attacker, target, damage, IsFelt: damage > 0 && skillSpec is not { IsSelf: true },
            IsKilled: targetHp == 0, IsOwnHp: isOwnAccepted);
        AfterHit(hitDelay, () => ReactToHit(hit));
    }

    private void OnMyAttackResult(Int64 target, Int32 damage, Int32 targetHp, SkillSpec? skillSpec,
                                  ((float X, float Y) From, (float X, float Y) To)? server)
    {
        _hits++;
        if (targetHp == 0)
        {
            _kills++;
            _reflectKills += skillSpec is { IsSelf: true } ? 1 : 0;
            Main.Log($"처치 unit={target}");
        }

        var isAcross = server is { } judgedAt
            && ZoneLayout.ZoneIdOf(judgedAt.To.X, judgedAt.To.Y)
                != ZoneLayout.ZoneIdOf(judgedAt.From.X, judgedAt.From.Y);
        if (isAcross)
        {
            _hitsAcross++;
        }

        // 자동 순회 중엔 줄이 너무 많아 알리지 않는다.
        if (!_isTouring)
        {
            var who = _others.GetValueOrDefault(target) is { Kind: UnitKind.Player } ? "플레이어" : "몬스터";
            var judged = string.Empty;
            // 반사 처치는 사거리가 없다
            if (server is { } s && skillSpec is not { IsSelf: true })
            {
                var distance = MathF.Sqrt(((s.To.X - s.From.X) * (s.To.X - s.From.X))
                        + ((s.To.Y - s.From.Y) * (s.To.Y - s.From.Y)));
                var range = skillSpec?.Range ?? 0f;
                judged = isAcross
                    ? $" · 서버 판정 거리 {distance:F1} (사거리 {range:0.#} + 경계 여유 {Skills.GhostRangeSlack:F0}, 존 " +
                    $"{ZoneLayout.ZoneIdOf(s.To.X, s.To.Y)})"
                    : $" · 서버 판정 거리 {distance:F1} (사거리 {range:0.#})";
            }

            var name = skillSpec?.Name ?? "공격";
            _hud.AddSystemLine(targetHp == 0 ? $"{name}: {who}에게 {damage} 피해, 쓰러뜨렸습니다.{judged}"
                    : $"{name}: {who}에게 {damage} 피해 (남은 HP {targetHp}){judged}");
        }
    }

    /// <summary>
    /// 판정은 서버가 한다: 여기서 거르는 것은 보내 봐야 거절될 것(사거리 밖·쿨다운·시전 중)뿐이다.
    /// <paramref name="slot"/>이 없으면(자동 공격) 뒤 칸(큰 기술)부터 고른다.
    /// </summary>
    private void TryAttackNearest(Int32? slot = null)
    {
        if (_myHp <= 0 || _main.Link is not { IsConnected: true } link)
        {
            return;
        }

        var isManual = slot is not null;
        if (slot is { } pressed && pressed >= _myClass.Skills.Count)
        {
            _hud.AddSystemLine($"{_myClass.Name}의 기술은 {SkillKeys()}입니다.");
            return;
        }

        if (slot is { } self && _myClass.Skills[self].IsSelf)
        {
            TryUseSelfSkill(self, isManual: true);
            return;
        }

        if (_cast.IsCasting(Now))
        {
            if (isManual)
            {
                _hud.AddSystemLine($"시전 중입니다 ({_cast.Until - Now:F1}초).");
            }

            return;
        }

        // 다른 존 대상은 서버가 사거리에 여유를 더하므로 여기서도 더한다(Docs/zone-boundary-combat.html).
        // 가장 가까운 하나만 보면 안 된다: 그것이 사거리 밖일 때 조금 더 멀지만 여유 덕에 닿는 다른 존 대상을 놓친다.
        var candidates = _others
            .Where(pair => pair.Value.Hp > 0
                && (pair.Value.Kind == UnitKind.Monster || (_isPvpOn && pair.Value.Kind == UnitKind.Player)))
            .Select(pair => (pair.Key, pair.Value.Kind,
                Distance: MathF.Sqrt(((pair.Value.X - _x) * (pair.Value.X - _x))
                    + ((pair.Value.Y - _y) * (pair.Value.Y - _y))),
                Slack: ZoneLayout.ZoneIdOf(pair.Value.X, pair.Value.Y) == _zoneId ? 0f : Skills.GhostRangeSlack))
            .OrderBy(candidate => candidate.Distance)
            .ToList();
        var nearest = candidates.FirstOrDefault();
        if (nearest.Key == 0)
        {
            if (isManual)
            {
                _hud.AddSystemLine(_isPvpOn ? "보이는 대상이 없습니다." : "보이는 몬스터가 없습니다. (P: 플레이어도 대상에)");
            }

            return;
        }

        // 걷는 중엔 시전 없는 기술만: 걸으면 서버가 시전을 취소한다. 막 멈춘 직후도 걷는 것으로 본다(마지막 이동이 다음 서버 틱에 들어간다).
        var isWalking =
            _isTouring || (_main.Options.Goto is not null && !_hasReachedGoto)
            || Now - _steppedAt < StandStillBeforeCast;
        Int32[] skillIndices = slot is { } only
            ? [only]
            : [.. Enumerable.Range(0, _myClass.Skills.Count).Reverse()
                .Where(index => !_myClass.Skills[index].IsSelf && (!isWalking || _myClass.Skills[index].CastMs == 0))];
        SendFirstReadySkill(link, skillIndices, candidates, nearest, isManual);
    }

    private void SendFirstReadySkill(GameLink link, Int32[] skillIndices,
        List<(Int64 Key, UnitKind Kind, float Distance, float Slack)> candidates,
        (Int64 Key, UnitKind Kind, float Distance, float Slack) nearest, bool isManual)
    {
        foreach (var index in skillIndices)
        {
            var skill = _myClass.Skills[index];
            var target = candidates.FirstOrDefault(candidate => candidate.Distance <= skill.Range + candidate.Slack);
            if (target.Key == 0)
            {
                if (isManual)
                {
                    var what = nearest.Kind == UnitKind.Player ? "플레이어" : "몬스터";
                    var slack = nearest.Slack > 0 ? $" + 경계 여유 {nearest.Slack:F0}" : string.Empty;
                    _hud.AddSystemLine(
                        $"{skill.Name} 사거리({skill.Range:0.#}{slack}) 밖입니다. 가장 가까운 {what}까지 {nearest.Distance:F1}");
                }

                continue;
            }

            if (Now < _skillReadyTimes[index])
            {
                if (isManual)
                {
                    _hud.AddSystemLine($"{skill.Name} 재사용 대기 중 ({_skillReadyTimes[index] - Now:F1}초)");
                }

                continue;
            }

            if (!HasMpFor(skill, isManual))
            {
                continue;
            }

            link.Send(PacketId.C2ZAttack, Packets.Attack(skill.NeedsTarget ? target.Key : 0, skill.Id));
            _hud.IncrementSent();
            // 시전 기술은 서버의 시전 시작 통지가 동작을 정하므로 예측하지 않는다.
            if (skill.CastMs == 0 && _mine is not null)
            {
                if (ViewOf(target.Key) is { } targetView)
                {
                    _mine.FaceTowards(targetView.Position);
                }

                _mine.PlayAttack(skill.Clip, skill.HitMs);
                _prediction.OnSent(skill.Id, Now);
            }

            _skillReadyTimes[index] = AttackCooldown.OnSent(Now, skill.Cooldown);
            // 시전 통지가 오기 전에도 다른 기술을 보내지 않게 미리 막는다(통지가 오면 그 값으로 맞추고, 거절되면 푼다).
            _cast.OnSent(skill, Now);
            _attacksSent++;
            return;
        }
    }

    /// <summary>결과는 EffectStart 통지로 온다.</summary>
    private void TryUseSelfSkill(Int32 index, bool isManual)
    {
        if (_myHp <= 0 || _main.Link is not { IsConnected: true } link)
        {
            return;
        }

        var skill = _myClass.Skills[index];
        if (!SelfSkillCooldown.CanSend(_cast.IsCasting(Now), Now, _skillReadyTimes[index]))
        {
            if (isManual)
            {
                _hud.AddSystemLine(_cast.IsCasting(Now)
                    ? $"시전 중입니다 ({_cast.Until - Now:F1}초)."
                    : $"{skill.Name} 재사용 대기 중 ({_skillReadyTimes[index] - Now:F1}초)");
            }

            return;
        }

        if (!HasMpFor(skill, isManual))
        {
            return;
        }

        link.Send(PacketId.C2ZAttack, Packets.Attack(0, skill.Id));
        _hud.IncrementSent();
        // 미리 쿨다운을 건다. 서버가 거절하면(Z2CAttackRejected) 보내기 전 값으로 되돌린다.
        _skillReadyTimes[index] = _selfSkill.OnSent(skill.Id, index, _skillReadyTimes[index], Now, skill.Cooldown);
        _attacksSent++;
    }

    private void TryAutoReflect()
    {
        var index =
            _myClass.Skills.Select((skill, slot) => skill.IsSelf ? slot : -1).FirstOrDefault(slot => slot >= 0, -1);
        if (index < 0 || Now < _reflectUntil || Now < _skillReadyTimes[index])
        {
            return;
        }

        var hasNearMonster = _others.Values.Any(other => other.Kind == UnitKind.Monster && other.Hp > 0
            && ((other.X - _x) * (other.X - _x)) + ((other.Y - _y) * (other.Y - _y)) <= ReflectNear * ReflectNear);
        if (hasNearMonster)
        {
            TryUseSelfSkill(index, isManual: false);
        }
    }

    private string ReflectTag() => ReflectSecondsLeft() is > 0 and var left ? $"  [반사 {left}]" : string.Empty;

    private Int32 ReflectSecondsLeft() => (Int32)Math.Ceiling(Math.Max(0, _reflectUntil - Now));

    // 남은 초가 바뀔 때만 다시 쓴다: 프레임마다 글자를 바꾸지 않게.
    private void RefreshReflectLabel()
    {
        var left = ReflectSecondsLeft();
        if (left != _reflectShownSeconds && _mine is not null)
        {
            _reflectShownSeconds = left;
            _mine.DisplayName = MyLabel();
        }
    }

    // 요약 줄의 이름이라 바꾸지 않는다(CLAUDE.md 클라이언트 자동 확인의 rejected=이유:수).
    private static string RejectName(Byte reason) => reason switch
    {
        (Byte)AttackReject.UnknownSkill => "skill",
        (Byte)AttackReject.AttackerDead => "attackerDead",
        (Byte)AttackReject.NoTarget => "noTarget",
        (Byte)AttackReject.TargetDead => "targetDead",
        (Byte)AttackReject.OutOfRange => "range",
        (Byte)AttackReject.Cooldown => "cooldown",
        (Byte)AttackReject.Casting => "casting",
        (Byte)AttackReject.NotEnoughMp => "mp",
        _ => $"#{reason}",
    };
}
