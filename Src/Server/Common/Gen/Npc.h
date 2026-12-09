// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/npc.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
#pragma once

#include <cstdint>

namespace Common
{
    // NPC 가 하는 일(npcs.csv 의 role 열). 서버는 상점(Shop)만 본다(거리 검사). 마을 사람(Villager)은 클라이언트만 그린다 --
    // 제자리 둘레를 걷는 연출이고 서버 유닛이 아니다(시야·틱·출현 통지를 타지 않는다).
    enum class ENpcRole : uint8_t
    {
        None = 0,
        // 상점 주인. 클릭하면 상점 창(C2ZNpcShopBuy 는 이 NPC 와 같은 존·거리 안에서만)
        Shop = 1,
        // 마을 사람(클라이언트 연출만, 둘레 wander 반지름 안을 걷는다)
        Villager = 2,
    };

    // 상점 NPC 와 이만큼 안에 있어야 산다(서버 판정). 클라이언트는 NPC 를 누르면 이 안까지 걸어간 뒤 창을 연다.
    // 이동 확정이 틱 끝이라 클라이언트가 본 내 위치와 서버 위치가 조금 다를 수 있어 줍기(3)보다 넉넉하다.
    inline constexpr float kNpcShopRange = 8.0f;

    // 한 번에 살 수 있는 개수 상한(1~이 값). 값 x 개수가 넘치지 않게 하는 상한이기도 하다
    inline constexpr int32_t kMaxShopBuyCount = 99;
}

// `Common::` 없이 바로 쓰기 위한 전역 노출. enum class 라 열거자는 여전히 타입 이름으로 한정한다.
using Common::ENpcRole;
