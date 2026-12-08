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
        self.WLock()->CancelRequest();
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

void MoveComponent::HandleMove(const PlayerContext& context, const Common::C2ZMove& packet)
{
    // NaN 은 경계 판정을 통과해 존 이동으로 번지고(std::clamp 도 NaN 을 돌려준다) 전원에게 팬아웃된다.
    // 한계: 거리 상한(move.max_step)은 순간이동만 막는 선이고 시간 기반 속도 검사는 아직 없다.
    const float x = packet.move.x;
    const float y = packet.move.y;
    if (context.player.IsDead())
    {
        // 클라이언트도 막지만 서버가 권위다.
        return;
    }
    if (!context.player.Get<MoveComponent>().WLock()->TryRequestMove(x, y, context.zone.GetLimits().maxMoveStep))
    {
        LOG.Warning(ELogCategory::Zone, "받을 수 없는 이동 좌표, 버림")
            .KV("PlayerId", context.player.GetPlayerId()).KV("X", x).KV("Y", y);
        return;
    }

    // 여기서 통지하지 않는다: 틱 끝(Zone::UpdateAoi)에 받는 사람마다 한 통으로 나간다. 입력마다 보내면 "입력 x 보는 사람" 통이 된다.
}
