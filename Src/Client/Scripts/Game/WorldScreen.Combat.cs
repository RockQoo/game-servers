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
                _swings.Remove(_myId);
            }

            if (_selfSkill.OnRejected(refusedSkill, reason, Now) is { } restore)
            {
                // 서버가 쓰지 않은 쿨다운을 되돌린다(Cooldown 이면 잠시 뒤 다시)
                _skillReadyTimes[restore.Slot] = restore.ReadyAt;
            }
            else if (AttackCooldown.OnRejected(_mySkills, _skillReadyTimes, refusedSkill, reason,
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
                    _cast.OnCastStart(notify.DurationMs, spec?.LastHitMs ?? 0, Now);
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

            case SkillPhase.Swing:
                if (isMine && spec is { } swung)
                {
                    _cast.OnSwing(swung, Now);
                }

                // 첫 타격 결과보다 먼저 동작을 튼다. 내 시전 없는 기술은 보낼 때 이미 틀었다(예측).
                if (!isMine || spec is not { CastMs: 0 })
                {
                    StartSwing(notify.Caster, notify.Skill, spec);
                }

                break;

            case SkillPhase.Launch:
                // 투사체는 쏘는 순간 동작을 튼다(맞았다는 통지는 닿은 뒤에 온다). 내 것은 보낼 때 이미 틀었다.
                if (!isMine)
                {
                    ViewOf(notify.Caster)?.PlayAttack(spec?.Clip ?? string.Empty, spec?.FirstHitMs ?? 0);
                }

                var from = ViewOf(notify.Caster)?.Position ?? ToWorld(notify.CasterAt.X, notify.CasterAt.Y);
                var target = notify.Target;
                // 직선 투사체는 따라가지 않고 멈추는 자리(aimAt)로 곧게 난다.
                Func<Vector3?> follow = spec is { IsStraightProjectile: true }
                    ? () => null
                    : () => ViewOf(target)?.Position;
                _skillEffects.ShowProjectile(from, ToWorld(notify.AimAt.X, notify.AimAt.Y), follow,
                    notify.DurationMs / SkillSpec.MsPerSecond);
                break;

            case SkillPhase.Move:
                OnCasterMove(notify, spec, isMine);
                return;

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

    // 돌진·점멸: 서버는 요청 순간 옮겼다. 결과(판정)와 상관없이 이 자리를 받아들인다.
    // 내 것은 미끄러지는 동안 걷기를 막는다: 걸음이 미끄러지는 목표를 바꾸면 돌진이 중간에 꺾여 보인다.
    private void OnCasterMove(Packets.Z2CSkillNotify notify, SkillSpec? spec, bool isMine)
    {
        var seconds = notify.DurationMs / (float)SkillSpec.MsPerSecond;
        if (isMine)
        {
            AdoptForcedPosition(notify.AimAt.X, notify.AimAt.Y);
            _dodgeLockUntil = Math.Max(_dodgeLockUntil, Now + seconds);
            _casterMovedMe++;
        }

        ViewOf(notify.Caster)?.DashTo(ToWorld(notify.AimAt.X, notify.AimAt.Y), seconds,
            spec is { CasterMove: SkillMove.Blink });
    }

    // 서버는 이미 그 자리로 옮겼다(뒤따르는 이동 알림도 같은 자리). 걸어가지 않고 빠르게 미끄러지게만 그린다.
    private void OnKnockBack(Int64 target, float x, float y)
    {
        if (target == _myId)
        {
            AdoptForcedPosition(x, y);
            _dodgeLockUntil = Math.Max(_dodgeLockUntil, Now + KnockDodgeLockSeconds);
            _knockedMe++;
        }

        if (ViewOf(target) is { } view)
        {
            view.KnockTo(ToWorld(x, y));
            _knockbacks++;
        }
    }

    // 서버가 옮긴 내 자리(넉백·돌진·점멸). 서버는 이 좌표를 되보낼 때까지 그 전에 보낸 내 이동을 버린다(EMoveReject.Knocked). 바로 되보낸다.
    private void AdoptForcedPosition(float x, float y)
    {
        (_x, _y) = (x, y);
        (_serverX, _serverY) = (x, y);
        SendCorrectedMove(PacketId.C2ZMove, Packets.Move(x, y));
        _isMoveDirty = false;
        _moveSentAt = Now;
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
            // 내가 보는 방향은 다음 기술의 조준이라 결과로 돌리지 않는다(범위 기술은 대상이 여럿이다).
            if (targetView is not null && attacker != _myId)
            {
                attackerView.FaceTowards(targetView.Position);
            }

            // Swing 으로 이미 튼 동작(둘째 타격부터 포함)은 다시 틀지 않는다: 다시 틀면 닿는 순간이 또 밀린다.
            if (!isProjectile && !isConfirmed && !IsSwingPlaying(attacker, skill))
            {
                attackerView.PlayAttack(skillSpec?.Clip ?? string.Empty, skillSpec?.FirstHitMs ?? 0);
            }

            // 맞은 쪽 반응은 칼·손이 닿는 순간에. 투사체는 이미 닿은 뒤라 늦추지 않는다.
            // 서버는 타격 시각에 결과를 보내므로 동작을 먼저 틀었으면(Swing·내 예측) 남은 시간은 거의 0 이다.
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

        // 자동 순회·제자리 자동 공격 중엔 줄이 너무 많아 알리지 않는다.
        if (!_isTouring && !_main.Options.IsFightEnabled)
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
        (Byte)AttackReject.BadAim => "badAim",
        _ => $"#{reason}",
    };
}
