#pragma once

#include "Unit/ClientRoute.h"
#include "Unit/CombatComponent.h"
#include "Unit/MoveComponent.h"
#include "Unit/SlotArray.h"
#include "Unit/UnitComponent.h"

#include "Server/Common/Src/Ids.h"
#include "Server/Common/Src/Packet/ZoneLinkPackets.h"
#include "Server/Common/Src/Packet/ZonePackets.h"
#include "Server/Core/Src/Network/SessionId.h"

namespace Core
{
    class SessionHolder;
}

class Zone;

class ZoneUnitOfWork;

// 유닛마다 다른 값은 넣지 않는다(모든 유닛이 같은 것을 받는다).
struct UnitTickContext final
{
    int64_t nowUt{};
    float deltaSeconds{};

    // 틱마다 한 번 읽어 모두에게 같은 값을 준다.
    CombatComponent::Clock::time_point now{};

    Zone* zone{};
};

// 플레이어·몬스터가 한 컨테이너에 섞여 unitId 공간이 하나다: 플레이어는 playerId 와 같은 값, 몬스터는 겹치지 않게 따로 발급.
// 유닛 전체 잠금은 없고 칸(EUnitComponent)마다 자기 잠금이다 -- 같은 유닛의 다른 칸은 동시에 돈다.
// 칸 배열·_unitId·_type·_zoneId 는 생성 뒤 바뀌지 않아 잠그지 않고 읽는다.
class Unit
{
public:
    using SPtr = std::shared_ptr<Unit>;
    using WPtr = std::weak_ptr<Unit>;

    enum class EType : uint8_t
    {
        Player,
        Monster,
        Loot,

        // 시야 격자에만 들고 컨테이너에는 없다: 틱·FindUnit·몬스터 대상 찾기·받는 사람에서 빠진다. 클라이언트에는 원래 종류로 보인다.
        Ghost,
    };

    Unit(const Common::UnitId unitId, const EType type, const Common::ZoneId zoneId, const float x, const float y);

    virtual ~Unit() = default;

    Unit(const Unit&) = delete;
    Unit& operator=(const Unit&) = delete;

    [[nodiscard]] Common::UnitId GetUnitId() const noexcept { return _unitId; }
    [[nodiscard]] EType GetType() const noexcept { return _type; }
    [[nodiscard]] bool IsPlayer() const noexcept { return _type == EType::Player; }

    [[nodiscard]] Common::ZoneId GetZoneId() const noexcept { return _zoneId; }

    // 전제: 칸이 차 있다. 있을지 모르면 Find.
    template <UnitComponentType T>
    [[nodiscard]] Core::RwLocked<T>& Get() noexcept
    {
        return *Find<T>();
    }

    template <UnitComponentType T>
    [[nodiscard]] const Core::RwLocked<T>& Get() const noexcept
    {
        return *Find<T>();
    }

    template <UnitComponentType T>
    [[nodiscard]] Core::RwLocked<T>* Find() noexcept
    {
        auto* const slot = _components.Find<UnitComponentSlot<T>>(T::kSlot);
        return slot == nullptr ? nullptr : &slot->Get();
    }

    template <UnitComponentType T>
    [[nodiscard]] const Core::RwLocked<T>* Find() const noexcept
    {
        const auto* const slot = _components.Find<const UnitComponentSlot<T>>(T::kSlot);
        return slot == nullptr ? nullptr : &slot->Get();
    }

    [[nodiscard]] Common::Position GetPosition() const;

    // 전투 칸이 없는 유닛은 죽지 않는다.
    [[nodiscard]] bool IsDead() const;

    [[nodiscard]] virtual Common::UnitAppearInfo Describe() const;

    // 몬스터는 종류 번호, 플레이어는 직업, 룻은 아이템 종류.
    [[nodiscard]] virtual uint8_t GetVariant() const noexcept { return 0; }

    // TICK 레인에서 다른 유닛들과 동시에 불린다(UnitContainer::Tick 병렬).
    virtual void Tick(const UnitTickContext& context);

    // UoW 는 모델 목록을 들지 않는다: 무엇을 되돌릴지는 유닛만 안다.
    virtual void RollbackUoW(const ZoneUnitOfWork& unitOfWork) noexcept;

    // 주인 없는 유닛(몬스터)은 무효 id.
    [[nodiscard]] virtual Core::SessionId GetClientSessionId() const noexcept;
    [[nodiscard]] virtual ClientRoute GetClientRoute() const noexcept;

    // 올릴 곳이 없는 유닛은 nullptr.
    [[nodiscard]] virtual Core::SessionHolder* GetWorldLink() const noexcept;

    // 존 이동 중복 요청을 막는다: 존A -> World -> 존B 여러 홉 동안 틱이 돌고 경계 밖 좌표가 남아 매 틱 다시 요청하게 된다.
    // 원자값인 이유: TICK 이 세우고(CAS) BASIC(되돌아온 입장)·TICK(World 링크 없음)이 내린다.
    [[nodiscard]] bool TryBeginZoneCrossing() noexcept
    {
        bool isCrossing = false;
        return _isCrossingZone.compare_exchange_strong(isCrossing, true, std::memory_order_acq_rel);
    }

    void EndZoneCrossing() noexcept { _isCrossingZone.store(false, std::memory_order_release); }

    [[nodiscard]] bool IsCrossingZone() const noexcept
    {
        return _isCrossingZone.load(std::memory_order_acquire);
    }

    // 이동 칸에 아직 걷어가지 않은 이동 표시가 있다. 거짓이면 위치가 지난 시야 갱신 그대로다(이동 칸을 잠그지 않고 거른다).
    // 원자값인 이유: 이동 칸이 잠금 안에서 바꾸고(TICK 확정·BASIC 입장 순간이동) 시야 갱신(TICK)이 잠금 없이 읽는다.
    [[nodiscard]] bool HasMoveMark() const noexcept { return _moveMarks.hasMoved.load(std::memory_order_acquire); }

    // GetPosition 과 같은 값을 이동 칸 잠금 없이 읽는다. 원자값인 이유는 HasMoveMark 와 같다.
    // 몬스터 대상 찾기처럼 여러 워커가 같은 플레이어 위치를 틱마다 읽는 곳에서 쓴다: 읽기 잠금도 잠금 안 계수기를 써 캐시 줄이 워커 사이를 오간다.
    [[nodiscard]] Common::Position GetPositionUnlocked() const noexcept
    {
        return _moveMarks.position.load(std::memory_order_acquire);
    }

    // 콘텐츠 잠금: 변경(UnitOfWork)이 "떠난다" 통지(존 이동 요청·퇴장 완료)보다 늦게 World 에 닿지 않게 한다 -- 늦으면 World 가
    // 이미 스냅샷을 보냈거나 캐시를 지워 그 변경을 잃는다. UoW 는 열 때부터 전송까지 공유, 떠난다 통지는 독점으로 쥐고 보낸다.
    // 전제: 공유로 쥔 쪽은 잠근 뒤 IsCrossingZone 을 다시 보고, 서 있으면 변경하지 않는다.
    [[nodiscard]] std::shared_lock<std::shared_mutex> LockContentShared()
    {
        return std::shared_lock(_contentGate);
    }

    [[nodiscard]] std::unique_lock<std::shared_mutex> LockContentExclusive()
    {
        return std::unique_lock(_contentGate);
    }

    // 전제: 퇴장(BASIC)이 지우기 직전에 부른다. 존 이동이면 시야 갱신(TICK)이 사라짐 대신 고스트로 바꿔 끼우게 표시한다.
    // 이유를 표시로 옮기는 자리는 여기 하나다(테스트도 이것을 부른다).
    void PrepareLeave(const Common::ELeaveReason reason) noexcept
    {
        FreezeContent();
        if (reason == Common::ELeaveReason::Handoff)
        {
            _hasLeftByHandoff.store(true, std::memory_order_release);
        }
    }

    [[nodiscard]] bool HasLeftByHandoff() const noexcept { return _hasLeftByHandoff.load(std::memory_order_acquire); }

protected:
    // 생성자에서만 부른다: 틱이 돈 뒤 칸이 바뀌면 잠금 없이 읽는 배열이 흔들린다.
    template <UnitComponentType T, typename... Args>
    void AddComponent(Args&&... args)
    {
        if (!_components.TryEmplace<UnitComponentSlot<T>>(T::kSlot, std::forward<Args>(args)...))
        {
            throw std::logic_error("유닛 컴포넌트 칸을 두 번 채웠다");
        }
    }

private:
    // 존 이동 표시를 세워 변경을 막는다: 지운 유닛이 이번 틱 끝까지 살아 있는 동안 새 변경을 만들지 않게.
    void FreezeContent() noexcept { _isCrossingZone.store(true, std::memory_order_release); }

    const Common::UnitId _unitId;
    const EType _type;
    Common::ZoneId _zoneId;

    SlotArray<EUnitComponent, IUnitComponentSlot> _components;

    std::atomic<bool> _isCrossingZone{false};
    MoveMarks _moveMarks;
    std::atomic<bool> _hasLeftByHandoff{false};
    std::shared_mutex _contentGate;
};
