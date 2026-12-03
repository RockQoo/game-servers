#include "pch.h"
#include "Unit/MoveComponent.h"

#include "Player/Player.h"
#include "Zone/Zone.h"

namespace
{
    // 이동 요청 하나가 옮길 수 있는 최대 거리(월드 단위). 존 한 변(100)과 같다.
    constexpr float kMaxMoveStep = 100.0f;
}

void MoveComponent::RegisterHandlers(PlayerPacketDispatcher& packetDispatcher)
{
    packetDispatcher.Register(&MoveComponent::HandleMove);
}

void MoveComponent::Tick(Core::RwLocked<MoveComponent>& self, Unit& owner, const UnitTickContext& context)
{
    // **요청이 없는 틱이 대부분**이라 읽기 잠금으로 먼저 거른다 -- 여기서 바로 쓰기 잠금을 잡으면 그 존의
    // 유닛 전원이 매 틱 배타 구간을 통과한다.
    if (!self->HasRequest())
    {
        return;
    }

    float crossedX = 0.0f;
    float crossedY = 0.0f;
    bool crossed = false;

    {
        auto move = self.WLock();
        if (!move->HasRequest())
        {
            // 읽기 잠금을 놓은 사이에 누가 취소했다.
            return;
        }

        const auto requestedX = move->GetRequestedX();
        const auto requestedY = move->GetRequestedY();

        if (context.zone != nullptr && !context.zone->GetDef().Contains(requestedX, requestedY))
        {
            // **아직 위치를 확정하지 않는다.** 대상 존을 찾지 못해 World 가 되돌려 보낼 수도 있으므로,
            // 확정은 새 존의 입장 처리가 Teleport 로 한다.
            move->CancelRequest();
            crossedX = requestedX;
            crossedY = requestedY;
            crossed = true;
        }
        else
        {
            move->ApplyRequest();
        }
    }

    if (!crossed)
    {
        return;
    }

    // **쓰기 잠금을 놓은 뒤에 신고한다.** 신고가 존의 수집 통 잠금을 잡는다.
    if (owner.TryBeginZoneCrossing())
    {
        context.zone->ReportCrossing(owner.GetUnitId(), crossedX, crossedY);
    }
}

void MoveComponent::HandleMove(const PlayerContext& context, const Common::C2ZMove& packet)
{
    // ① 검증. 지금은 형식 검사뿐이고(디스패치 앞에서 끝난다), 속도 클램프·어뷰즈 검사·이동금지 상태 확인이
    //    붙을 자리가 여기다 -- 직전 위치를 읽어야 하는데 그게 이 레인에서 안전한 이유가 이 컴포넌트가 잠금을
    //    갖는 이유다.
    // ② 요청만 기록한다. 실제 위치 확정과 경계 판정은 TICK 이 다음 틱에 한다.
    //
    // **유한한 값이고, 한 번에 존 하나보다 멀리 가지 않는 요청만 받는다.** NaN 은 경계 판정을 통과해 존 이동으로
    // 번지고(std::clamp 도 NaN 을 그대로 돌려준다), 전원에게 그대로 팬아웃된다. 거리 상한은 시간 기반 속도 검사가
    // 아니라 "월드 끝에서 끝으로 순간이동"을 막는 선이다.
    const float x = packet.move.x;
    const float y = packet.move.y;
    if (context.player.Combat().IsDead())
    {
        // 죽은 사람은 부활할 때까지 제자리다. 클라이언트도 막지만 서버가 권위다.
        return;
    }
    {
        auto move = context.player.Get<MoveComponent>().WLock();
        const float dx = x - move->GetRequestedX();
        const float dy = y - move->GetRequestedY();
        if (!std::isfinite(x) || !std::isfinite(y) || dx * dx + dy * dy > kMaxMoveStep * kMaxMoveStep)
        {
            LOG.Warning(ELogCategory::Zone, "받을 수 없는 이동 좌표, 버림")
                .KV("PlayerId", context.player.GetPlayerId()).KV("X", x).KV("Y", y);
            return;
        }
        move->RequestMove(x, y);
    }

    // ③ 통지는 틱을 기다리지 않고 즉시, **움직인 사람 둘레(AOI)에만.** 요청(C2ZMove)과 통지(Z2CMoveNotify)는
    //    id도 본문도 다르다 -- 받는 쪽은 "누가" 움직였는지 알아야 하므로 유닛 id 를 앞에 붙인다.
    //    둘레는 격자에 기록된 칸 기준이라 칸을 막 넘은 이동은 한 틱 늦게 반영된다(그 사이 새 둘레는 출현 통지로 받는다).
    context.zone.NotifyNear(context.player.GetUnitId(), Common::Z2CMoveNotify{context.player.GetUnitId(), packet.move});
}
