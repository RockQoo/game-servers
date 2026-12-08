#include "pch.h"
#include "Unit/MoveComponent.h"

#include "Player/Player.h"
#include "Zone/Zone.h"

void MoveComponent::RegisterHandlers(PlayerPacketDispatcher& packetDispatcher)
{
    packetDispatcher.Register(&MoveComponent::HandleMove);
}

void MoveComponent::Tick(Core::RwLocked<MoveComponent>& self, Unit& owner, const UnitTickContext& context)
{
    // 바로 쓰기 잠금을 잡으면 존의 유닛 전원이 매 틱 배타 구간을 통과한다.
    if (!self->HasRequest())
    {
        return;
    }

    // 기록 뒤 맞아 죽었을 수 있다: 남기면 부활 뒤 죽기 전 요청으로 움직인다. 전투 칸을 보고 놓은 뒤 이동 칸을 잡는다(겹쳐 잡지 않음).
    if (owner.IsDead())
    {
        (void)self.WLock()->ResetToPosition();
        return;
    }

    const auto crossed = self.WLock()->ApplyRequestWithin(context.zone != nullptr ? &context.zone->GetDef() : nullptr);
    if (!crossed)
    {
        return;
    }

    // 쓰기 잠금을 놓은 뒤에 신고한다: 신고가 존의 수집 통 잠금을 잡는다.
    if (owner.TryBeginZoneCrossing())
    {
        context.zone->ReportCrossing(owner.GetUnitId(), crossed->x, crossed->y);
    }
}

std::optional<Common::Position> MoveComponent::ApplyRequestWithin(const ZoneDef* const bounds) noexcept
{
    if (!_hasRequest)
    {
        // 읽기 잠금을 놓은 사이에 누가 취소했다.
        return std::nullopt;
    }

    if (bounds != nullptr && !bounds->Contains(_requestedX, _requestedY))
    {
        // 확정하지 않는다: World 가 대상 존을 못 찾아 되돌려 보낼 수 있다. 확정은 새 존의 입장 처리가 Teleport 로 한다.
        const Common::Position crossed{_requestedX, _requestedY};
        CancelRequest();
        return crossed;
    }

    ApplyRequest();
    return std::nullopt;
}

std::expected<void, MoveComponent::MoveRejection> MoveComponent::TryRequestMove(const MoveRequest& request,
                                                                               const ZoneLimits& limits) noexcept
{
    // 거절돼도 채운다: 시간은 흘렀다.
    _budget.Refill(request.now, request.moveSpeed, limits);
    const auto distance = MoveValidator::Validate(
        MoveValidator::Input{.dead = request.dead, .from = _accepted, .to = request.to, .budget = _budget.Available()}, limits);
    // 기다리는 동안 _accepted 는 보정 좌표 그대로라 distance 가 곧 보정 좌표에서의 거리다.
    const bool waiting = _correctedAt != Clock::time_point{};
    if (distance && (!waiting || *distance <= request.moveSpeed * limits.moveSpeedTolerance * kCorrectionNearSec))
    {
        _budget.Spend(*distance);
        _accepted = request.to;
        _correctedAt = {};
        RequestMove(request.to.x, request.to.y);
        return {};
    }

    MoveRejection rejection{.reason = distance ? _correctionReason : distance.error(), .correctTo = _accepted};
    if (rejection.reason == Common::EMoveReject::Dead)
    {
        rejection.silent = true;
        return std::unexpected(rejection);
    }
    if (waiting && request.now - _correctedAt < kCorrectionWait)
    {
        rejection.silent = true;
        rejection.dropped = ++_dropped;
        return std::unexpected(rejection);
    }

    _correctedAt = request.now;
    _correctionReason = rejection.reason;
    rejection.dropped = _dropped;
    rejection.rejects = ++_rejects;
    if (_rejectLoggedAt == Clock::time_point{} || request.now - _rejectLoggedAt >= kRejectLogInterval)
    {
        rejection.log = true;
        rejection.suppressed = std::exchange(_rejectsSinceLog, 0);
        _rejectLoggedAt = request.now;
    }
    else
    {
        ++_rejectsSinceLog;
    }
    return std::unexpected(rejection);
}

void MoveComponent::HandleMove(const PlayerContext& context, const Common::C2ZMove& packet)
{
    const MoveRequest request{
        .to = packet.move,
        .dead = context.player.IsDead(),
        .moveSpeed = context.player.GetClassSpec().moveSpeed,
        .now = context.receivedAt != Clock::time_point{} ? context.receivedAt : Clock::now(),
    };
    const auto result = context.player.Get<MoveComponent>().WLock()->TryRequestMove(request, context.zone.GetLimits());
    if (result)
    {
        // 여기서 통지하지 않는다: 틱 끝(Zone::UpdateAoi)에 받는 사람마다 한 통으로 나간다. 입력마다 보내면 "입력 x 보는 사람" 통이 된다.
        return;
    }

    const auto& rejection = result.error();
    if (rejection.silent)
    {
        // Dead 는 쓰러지는 순간 날아오던 이동(부활 통지 좌표로 양쪽이 맞춘다 -- ResetToPosition), 그 밖은 앞서 보낸 보정이 닿기 전 이동이다.
        return;
    }

    const Common::Z2CMoveCorrect correct{.position = rejection.correctTo, .reason = rejection.reason};
    Common::AssertDirection<Common::Z2CMoveCorrect, Common::EPacketDirection::Z2C>();
    context.zone.SendToClient(context.player.GetClientSessionId(), Common::Z2CMoveCorrect::kPacketId, Common::ToBytes(correct));

    // 끊지 않는다: 누적 횟수로 차단·원인 조사를 나중에 정할 수 있게 남기기만 한다.
    if (rejection.log)
    {
        LOG.Warning(ELogCategory::Zone, "이동 거절, 받아들인 마지막 요청 좌표로 되돌림")
            .KV("PlayerId", context.player.GetPlayerId()).KV("Reason", ToString(rejection.reason))
            .KV("X", packet.move.x).KV("Y", packet.move.y)
            .KV("AcceptedX", rejection.correctTo.x).KV("AcceptedY", rejection.correctTo.y)
            .KV("Rejects", rejection.rejects).KV("Suppressed", rejection.suppressed).KV("Dropped", rejection.dropped);
    }
}
