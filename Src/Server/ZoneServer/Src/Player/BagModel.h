#pragma once

#include "Player/PlayerModel.h"

#include "Server/Common/Src/ErrorCode.h"
#include "Server/Common/Src/ItemInfo.h"

namespace Core
{
    class UnitOfWork;
}

// 플레이어 한 명의 가방. 우편함(MailModel)과 같은 모양이다 -- 상태를 바꾸면 바뀐 내용을 Core::UnitOfWork 에
// 태스크로 남기고, 실제 World 전송·클라이언트 통지는 UnitOfWork 가 스코프를 벗어날 때 한다.
//
// **아이템은 전부 겹쳐 쌓인다(스택형).** 같은 종류를 더 넣으면
//
//   1. 덜 찬 묶음이 있으면 그 묶음의 개수만 늘린다            -> ItemCountTask(묶음 전체 새 개수, 같은 묶음 이전 개수)
//   2. 없으면(처음이거나 다 찼으면) 새 묶음을 만들고 itemId(RUID)를 발급한다 -> ItemAddTask(묶음 전체, ItemInfo::kEmpty)
//
// 즉 **itemId 는 묶음이 처음 생길 때 한 번만** 생긴다. 줍는 횟수만큼 id 가 늘지 않는다.
//
// 잠금 없이 값 그대로 든다 -- 만지는 곳은 그 사람의 BASIC 레인뿐이다(줍기·처치 즉시 지급·되돌리기·입장 스냅샷).
// 칸 정리·만료 같은 일이 다른 레인에서 붙으면 kLocked 를 적는다(Player/PlayerModel.h, 호출부가 컴파일 오류로 드러난다).
class BagModel
{
public:
    static constexpr EPlayerModel kSlot = EPlayerModel::Bag;

    // **시작 상태는 생성자로만 들어온다**(W2ZEnterZone 이 실어 온 World 캐시). AddItem 으로 넣으면 받은 것을
    // 도로 DB 에 쓰고 클라이언트에 "주웠다"고 알리게 된다(MailModel 생성자와 같은 이유).
    explicit BagModel(std::vector<Common::ItemInfo>&& initial);

    // count 개를 넣는다. 덜 찬 묶음부터 채우고(묶음 하나 maxStack 까지, zone.cfg bag.max_stack -- 호출부가 Zone::GetLimits 에서 꺼내 준다) 남으면 새 묶음을 만든다. 실패하면 **아무것도 바꾸지 않는다** --
    // 칸이 모자라는지를 먼저 계산하고 나서 바꾼다(반쯤 들어간 채 실패하면 롤백이 할 일이 생긴다).
    [[nodiscard]] EErrorCode AddItem(const EItemType itemType, const int32_t count, const int32_t maxStack, Core::UnitOfWork& unitOfWork);

    // ── 롤백 전용 ── 정상 경로가 남긴 태스크를 거꾸로 적용한다. 태스크는 받은 통(RollbackUnitOfWork)이 버린다.

    // 새 묶음을 되돌린다(묶음째 지운다).
    [[nodiscard]] EErrorCode RemoveStack(const Common::ItemId itemId, Core::UnitOfWork& unitOfWork);

    // 개수를 이전 값으로 되돌린다.
    [[nodiscard]] EErrorCode SetCount(const Common::ItemId itemId, const int32_t count, Core::UnitOfWork& unitOfWork);

    // ── 조회 ──

    [[nodiscard]] size_t GetStackCount() const noexcept { return _stacks.size(); }

    // 그 종류의 개수 합(묶음 여러 개를 더한다).
    [[nodiscard]] int64_t CountOf(const EItemType itemType) const noexcept;

    [[nodiscard]] const Common::ItemInfo* Find(const Common::ItemId itemId) const;

    [[nodiscard]] std::vector<Common::ItemInfo> Snapshot() const;

private:
    // 넣는 순서를 지키려고 벡터다(칸이 20개뿐이라 선형 탐색으로 충분하다).
    std::vector<Common::ItemInfo> _stacks;
};
