#pragma once

#include "Player/ClassSpec.h"
#include "Player/PlayerModel.h"
#include "Unit/Unit.h"

#include "Server/Core/Src/Network/SessionHolder.h"
#include "Server/Common/Src/PacketId.h"

class Zone;
class ZoneUnitOfWork;

// 권위 있는(authoritative) 플레이어 한 명. `Unit` 에 **주인이 있는 것**(클라이언트 연결,
// 그 사람만의 콘텐츠 모델)을 더한 것이 Player 다.
//
// **unitId 가 곧 playerId 다.** 존에 들어와 있다는 건 로그인을 통과했다는 뜻이라 항상 있다.
//
// **콘텐츠는 모델, 이동·전투는 컴포넌트다.** 칸(Unit)에는 이동과 전투(그 자리에서 스스로 일어남)를 채운다.
// 콘텐츠 모델(우편·재화·가방·레벨)은 모델 칸(EPlayerModel, Player/PlayerModel.h)에 하나씩 들어간다. Player 는 칸만 들고 콘텐츠를 모른다 --
// 모델을 채우고(Init), 틱을 돌리고, 되돌리고(Rollback), 스냅샷에 싣는 일은 콘텐츠 파일(PlayerMail·PlayerCurrency·PlayerBag·PlayerLevel)이
// 하고, 부르는 차례는 PlayerContents 가 정한다.
//
// **모델의 접근 레인**(새 모델을 붙일 때는 여기에 한 줄을 먼저 적을 것). kLocked 를 적은 모델만 RwLocked 이고, 나머지는 잠금이 없어
// **그 사람의 BASIC 레인에서만** 만진다 -- 다른 레인에서 만지게 되면 그 모델에 kLocked 를 적는다(호출부가 컴파일 오류로 드러난다):
//
//   Mail      kLocked.  BASIC 레인(요청 처리) + TICK 레인(만료 삭제, 만료 다시 시도 시각도 우편함 안에 있다)
//   Currency  BASIC 레인 전용(줍기·우편 구매)
//   Bag       BASIC 레인 전용(룻 줍기·처치 즉시 지급)
//   Level     BASIC 레인 전용(처치 경험치 지급·공격 피해 백분율). 둘레에 보이는 레벨은 전투 칸의 사본(PlayerLevel::ApplyLevelStats)
class Player final : public Unit
{
public:
    using SPtr = std::shared_ptr<Player>;

    // **공통 값만 받는다.** 콘텐츠 모델의 시작 상태는 W2ZEnterZone 이 실어 오고, 콘텐츠 파일의 Init 이 자기 필드만 꺼내 AddModel 로
    // 칸에 넣는다(PlayerContents::Init). **Init 은 존에 넣기(AddUnit) 전에 끝난다** -- 칸이 빈 Player 를 다른 레인이 볼 길이 없어서,
    // "빈 모델을 만들어 두고 나중에 채우는" 틈이 생기지 않는다.
    //
    // classSpec: 직업 수치(classes.csv 한 줄, 입장 패킷의 직업으로 존이 고른다). 콘텐츠가 아니라 그 사람의 성질이라 Player 가 직접 든다.
    // 값으로 들고 있어 표보다 오래 살아도 된다.
    // **기본 인자가 없다** -- 새로 Player 를 만드는 경로가 직업을 빠뜨리면 컴파일 오류다(조용히 다른 수치로 들어가지 않게, 리뷰 C1-06).
    // 테이블 없이 세우는 테스트는 Tests/TestClasses.h 의 수치를 명시해 넘긴다(Tests/TestPlayer.h).
    //
    // 전투 칸은 직업 HP·시작 레벨로 세운다. 저장된 레벨(최대 HP 는 직업 HP x 그 레벨의 hp_pct, Docs/levels.html)은
    // PlayerLevel::Init 이 레벨 모델을 넣으면서 전투 칸에 옮긴다 -- 이것도 AddUnit 전이다.
    Player(Core::SessionHolder& worldLink, const Core::SessionId clientSessionId,
           const Common::PlayerId playerId, const Common::ZoneId zoneId,
           const float x, const float y,
           const ClassSpec& classSpec);

    [[nodiscard]] Common::PlayerId GetPlayerId() const noexcept
    {
        // 값을 두 군데 들고 있지 않는다 -- 갈리면 DB 키와 레인 주인이 어긋난다.
        return Common::PlayerId{GetUnitId().Value()};
    }

    // 직업 수치. 만든 뒤 바뀌지 않으므로 잠금 없이 읽는다(기본 공격 판정 CombatComponent::HandleAttack).
    [[nodiscard]] const ClassSpec& GetClassSpec() const noexcept { return _classSpec; }

    // 출현 통지의 variant = 직업(클라이언트가 머리 위 이름 옆에 직업을 적는다). 고스트로 옆 존에 가도 같은 값이 간다.
    [[nodiscard]] uint8_t GetVariant() const noexcept override { return std::to_underlying(_classSpec.classId); }

    [[nodiscard]] Core::SessionId GetClientSessionId() const noexcept override
    {
        return _clientSessionId;
    }

    [[nodiscard]] Core::SessionHolder* GetWorldLink() const noexcept override
    {
        return &_worldLink;
    }

    // 컴포넌트 칸(Unit::Get)과 모델 칸(아래 Get)이 같은 이름이다. 제약(concept)이 달라 겹치지 않고, 이 선언이 없으면 아래 Get 이
    // Unit 쪽을 가린다.
    using Unit::Get;

    // 모델 칸을 채운다. **콘텐츠 파일의 Init 에서만, 존에 넣기(AddUnit) 전에** 부른다 -- 그 뒤로 칸 배열은 바뀌지 않으므로 잠그지 않고
    // 읽는다(Unit::AddComponent 와 같은 규칙). 같은 칸을 두 번 채우면 던진다.
    template <PlayerModelType T, typename... Args>
    void AddModel(Args&&... args)
    {
        auto& slot = _models.at(std::to_underlying(T::kSlot));
        if (slot != nullptr)
        {
            throw std::logic_error("플레이어 모델 칸을 두 번 채웠다");
        }
        slot = std::make_unique<PlayerModelSlot<T>>(std::forward<Args>(args)...);
    }

    // 그 칸의 모델. kLocked 를 적은 모델이면 `Core::RwLocked<T>&`, 아니면 `T&`(PlayerModelStorage). **칸이 비어 있으면 안 된다**
    // (입장 처리가 모든 콘텐츠의 Init 을 부른다). 비어 있으면 디버그는 assert, 그 밖에는 그 자리에서 프로세스를 멈춘다.
    template <PlayerModelType T>
    [[nodiscard]] PlayerModelStorage<T>& Get() noexcept
    {
        return SlotOf<T>().Get();
    }

    template <PlayerModelType T>
    [[nodiscard]] const PlayerModelStorage<T>& Get() const noexcept
    {
        return SlotOf<T>().Get();
    }

    // **패킷은 존이 여기로 내려보낸다**(Zone::Handle). 자기 것을 처리하고, 세계를 만지는
    // 일(브로드캐스트, 전송)은 zone 으로 되돌려 올린다 -- 그래서 zone 을 인자로 받는다.
    void Handle(Zone& zone, const PacketId packetId, const std::span<const byte> payload);

    // **TICK 레인에서 다른 플레이어와 동시에 불린다.** 자기 것만 만진다. 칸(이동·전투)을 돌린 뒤 콘텐츠 틱(PlayerContents::Tick).
    void Tick(const UnitTickContext& context) override;

    // 태스크를 역순으로 돌며 그 태스크의 콘텐츠 파일에 넘긴다(PlayerContents::Rollback). **되돌리는 방법은 그 모델을 가진 콘텐츠 파일만
    // 안다** -- UoW 는 모델 목록을 들고 있지 않고, Player 도 콘텐츠를 모른다.
    void RollbackUoW(const ZoneUnitOfWork& unitOfWork) noexcept override;

private:
    // 칸 번호가 타입마다 하나라 static_cast 가 안전하다(모델 목록 static_assert, PlayerContents.cpp). unique_ptr::get 은 const 함수라 const Get 도 이것 하나로 찾는다.
    template <PlayerModelType T>
    [[nodiscard]] PlayerModelSlot<T>& SlotOf() const noexcept
    {
        auto* const slot = static_cast<PlayerModelSlot<T>*>(_models.at(std::to_underlying(T::kSlot)).get());
        assert(slot != nullptr && "채우지 않은 플레이어 모델 칸");
        if (slot == nullptr) [[unlikely]]
        {
            std::abort();
        }
        return *slot;
    }

    // 존마다 World 연결이 하나라, 같은 존의 플레이어는 모두 같은 링크를 가리킨다.
    Core::SessionHolder& _worldLink;

    const Core::SessionId _clientSessionId;
    const ClassSpec _classSpec;

    // 콘텐츠 모델 칸. 배열은 입장 처리(Init, AddUnit 전) 뒤 불변이다.
    std::array<std::unique_ptr<IPlayerModelSlot>, kPlayerModelCount> _models{};
};
