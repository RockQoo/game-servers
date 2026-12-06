#pragma once

#include "Unit/CombatComponent.h"
#include "Unit/MoveComponent.h"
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

// 한 틱 동안 모든 유닛에게 같이 넘어가는 값. 유닛마다 다른 것은 여기 넣지 않는다.
struct UnitTickContext final
{
    int64_t nowUt{};
    float deltaSeconds{};

    // 전투(쿨다운·부활)용 단조 시각. 틱마다 한 번 읽어 모두에게 같은 값을 준다.
    CombatComponent::Clock::time_point now{};

    // 경계 판정에 쓴다. 넘어간 유닛은 여기에 스스로를 신고한다.
    Zone* zone{};
};

// 존 안에서 자리를 갖고 틱을 받는 것 하나. 플레이어와 몬스터의 공통 부분이다.
//
// **한 컨테이너에 섞여 들어가므로 unitId 공간이 하나다.** 플레이어는 자기 playerId 와 같은
// 값을 쓰고, 몬스터는 겹치지 않게 따로 발급한다.
//
// **컴포넌트**: 이동처럼 여러 레인이 같이 보는 상태는 칸(EUnitComponent)마다 하나씩 들어가고, 칸마다 자기 잠금을
// 갖는다(UnitComponent.h). **유닛 전체를 잠그는 잠금은 없다** -- 같은 유닛이라도 다른 칸은 동시에 돈다.
// 칸은 생성자에서만 채우고 그 뒤로 바뀌지 않으므로, 칸 배열 자체는 잠그지 않고 읽는다.
//
// **스레드 규약**
//   _components  배열은 생성 후 불변. 칸 안의 컴포넌트는 그 칸의 RwLocked 가 지킨다
//   _zoneId      BASIC 전용. 입장/퇴장이 전부 BASIC 이라 쓰는 쪽도 읽는 쪽도 한 레인이다
//   _unitId/_type  생성 후 불변이라 어느 레인에서 읽어도 안전하다
class Unit
{
public:
    using SPtr = std::shared_ptr<Unit>;

    enum class EType : uint8_t
    {
        Player,
        Monster,
        Loot,

        // 옆 존 유닛의 복제(GhostUnit). 시야 격자에만 들어가고 컨테이너에는 없다 -- 틱을 받지 않고, 찾기(FindUnit)·대상
        // 찾기·받는 사람 어디에도 걸리지 않는다. 클라이언트에는 원래 종류로 보인다(GhostUnit::Describe).
        Ghost,
    };

    Unit(const Common::UnitId unitId, const EType type, const Common::ZoneId zoneId, const float x, const float y);

    // 컨테이너가 기반 포인터로 들고 있다가 지운다 -- 가상 소멸자가 없으면 파생의 모델들이
    // 소멸하지 않는다.
    virtual ~Unit() = default;

    Unit(const Unit&) = delete;
    Unit& operator=(const Unit&) = delete;

    [[nodiscard]] Common::UnitId GetUnitId() const noexcept { return _unitId; }
    [[nodiscard]] EType GetType() const noexcept { return _type; }
    [[nodiscard]] bool IsPlayer() const noexcept { return _type == EType::Player; }

    [[nodiscard]] Common::ZoneId GetZoneId() const noexcept { return _zoneId; }
    void SetZoneId(const Common::ZoneId zoneId) noexcept { _zoneId = zoneId; }

    // 그 칸의 컴포넌트. **칸이 비어 있으면 안 된다**(유닛 종류마다 채우는 칸이 정해져 있다). 있을지 모르면 Find.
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

    // 그 칸이 비어 있으면 nullptr. 칸 번호가 타입마다 하나라 static_cast 가 안전하다.
    template <UnitComponentType T>
    [[nodiscard]] Core::RwLocked<T>* Find() noexcept
    {
        auto* slot = static_cast<UnitComponentSlot<T>*>(_components.at(std::to_underlying(T::kSlot)).get());
        return slot == nullptr ? nullptr : &slot->Get();
    }

    template <UnitComponentType T>
    [[nodiscard]] const Core::RwLocked<T>* Find() const noexcept
    {
        const auto* slot = static_cast<const UnitComponentSlot<T>*>(_components.at(std::to_underlying(T::kSlot)).get());
        return slot == nullptr ? nullptr : &slot->Get();
    }

    // 지금 위치. 이동 칸의 읽기 잠금을 잠깐 잡는다.
    [[nodiscard]] Common::Position GetPosition() const;

    // 죽어 있나. 전투 칸의 읽기 잠금을 잠깐 잡는다. 전투 칸이 없는 유닛은 죽지 않는다.
    [[nodiscard]] bool IsDead() const;

    // 처음 보는 사람에게 보낼 모습(Z2CUnitAppear 한 줄).
    [[nodiscard]] virtual Common::UnitAppearInfo Describe() const;

    // 종류 안의 모양(UnitAppearInfo::variant). 몬스터는 종류 번호, 플레이어는 직업, 룻은 아이템 종류, 기본은 0.
    [[nodiscard]] virtual uint8_t GetVariant() const noexcept { return 0; }

    // **TICK 레인에서, 다른 유닛들과 동시에 불린다**(UnitContainer::Tick 이 병렬로 돈다).
    // 기본은 채워진 칸을 0번부터 차례로 돌린다(틱 없는 칸은 건너뛴다). 파생은 칸 밖의 일(우편 만료 등)을 덧붙인다.
    virtual void Tick(const UnitTickContext& context);

    // ZoneUnitOfWork 가 실패했을 때 부른다. **무엇을 어떻게 되돌릴지는 자기만 안다** --
    // UoW 는 모델 목록을 들고 있지 않고 이 한 줄로 되돌린다. 기본은 "되돌릴 것이 없다".
    virtual void RollbackUoW(const ZoneUnitOfWork& unitOfWork) noexcept;

    // 변경 결과를 돌려줄 클라이언트. 주인이 없는 유닛(몬스터)은 무효 id다.
    [[nodiscard]] virtual Core::SessionId GetClientSessionId() const noexcept;

    // 변경을 World 로 올릴 링크. 존마다 연결이 하나라 그 존에 속한 유닛은 같은 것을 돌려준다.
    // 올릴 곳이 없는 유닛은 nullptr 다.
    [[nodiscard]] virtual Core::SessionHolder* GetWorldLink() const noexcept;

    // 존 이동을 요청해두고 아직 응답을 못 받은 상태. **중복 요청을 막는 자물쇠다** --
    // 존 이동은 존A -> World -> 존B 로 돌아오는 여러 홉이라, 그 사이에도 틱은 계속 돌고
    // 경계 밖 좌표도 그대로 남아 있어서 매 틱 다시 요청하게 된다.
    //
    // TICK 이 세우고(CAS), 퇴장 처리(BASIC)가 내린다 -- 레인이 둘이라 원자적이어야 한다.
    [[nodiscard]] bool TryBeginZoneCrossing() noexcept
    {
        bool expected = false;
        return _crossingZone.compare_exchange_strong(expected, true, std::memory_order_acq_rel);
    }

    void EndZoneCrossing() noexcept { _crossingZone.store(false, std::memory_order_release); }

    [[nodiscard]] bool IsCrossingZone() const noexcept
    {
        return _crossingZone.load(std::memory_order_acquire);
    }

    // **콘텐츠 잠금.** 변경(UnitOfWork)과 "떠난다"는 통지(존 이동 요청, 퇴장 완료)가 World 에
    // 도착하는 순서를 맞춘다. UnitOfWork 는 열 때부터 전송을 마칠 때까지 공유로 쥐고, 이동
    // 요청과 퇴장 완료는 독점으로 쥔 채 보낸다. 그래서 떠난다는 통지보다 늦게 나가는 변경이
    // 없다 -- 늦게 나가면 World 는 이미 스냅샷을 대상 존에 보냈거나 캐시를 지운 뒤라 그 변경을
    // 잃는다. 공유로 쥔 쪽은 잠근 뒤 IsCrossingZone 을 다시 보고, 서 있으면 변경하지 않는다.
    [[nodiscard]] std::shared_lock<std::shared_mutex> LockContentShared()
    {
        return std::shared_lock(_contentGate);
    }

    [[nodiscard]] std::unique_lock<std::shared_mutex> LockContentExclusive()
    {
        return std::unique_lock(_contentGate);
    }

    // **퇴장(BASIC)이 지우기 직전에 부른다.** 변경을 얼리고, 이유가 존 이동이면 시야 갱신(TICK)이 지운 목록을 볼 때
    // 사라짐 대신 고스트로 바꿔 끼우도록 표시한다. 이유를 표시로 옮기는 자리는 여기 하나다(테스트도 이것을 부른다).
    void PrepareLeave(const Common::ELeaveReason reason) noexcept
    {
        FreezeContent();
        if (reason == Common::ELeaveReason::Handoff)
        {
            _leftByHandoff.store(true, std::memory_order_release);
        }
    }

    [[nodiscard]] bool LeftByHandoff() const noexcept { return _leftByHandoff.load(std::memory_order_acquire); }

protected:
    // 칸을 채운다. **생성자에서만 부른다** -- 틱이 돌기 시작한 뒤에 칸이 바뀌면 잠금 없이 읽는 배열이 흔들린다.
    template <UnitComponentType T, typename... Args>
    void AddComponent(Args&&... args)
    {
        auto& slot = _components.at(std::to_underlying(T::kSlot));
        if (slot != nullptr)
        {
            throw std::logic_error("유닛 컴포넌트 칸을 두 번 채웠다");
        }
        slot = std::make_unique<UnitComponentSlot<T>>(std::forward<Args>(args)...);
    }

private:
    // PrepareLeave 만 부른다(이유를 표시로 옮기는 자리를 하나로 둔다). 잠금은 걸려 있어도 그대로 둔다 -- 지운 유닛이
    // 이번 틱 끝까지 살아 있는 동안 새 변경을 만들지 않게 한다.
    void FreezeContent() noexcept { _crossingZone.store(true, std::memory_order_release); }

    const Common::UnitId _unitId;
    const EType _type;
    Common::ZoneId _zoneId;

    std::array<std::unique_ptr<IUnitComponentSlot>, kUnitComponentCount> _components{};

    std::atomic<bool> _crossingZone{false};
    std::atomic<bool> _leftByHandoff{false};
    std::shared_mutex _contentGate;
};
