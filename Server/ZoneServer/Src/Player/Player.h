#pragma once

#include "Player/BagModel.h"
#include "Player/ClassSpec.h"
#include "Player/CurrencyModel.h"
#include "Player/LevelModel.h"
#include "Player/MailModel.h"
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
//
// **아래 두 줄이 곧 모델의 접근 규칙이다** -- 락이 없는 모델(_wallet)을 다른 레인에서 건드리면
// 그 순간 조용히 깨진다. 새 모델을 붙일 때는 여기에 한 줄을 먼저 적을 것.
//
//   _wallet   -- 값 그대로.  BASIC 레인(owner = playerId) 전용
//   _mailBox  -- RwLocked.    BASIC 레인(요청 처리) + TICK 레인(만료 삭제)
//   _bag      -- RwLocked.    BASIC 레인(룻 줍기). 우편함과 같은 모양으로 둔다
//   _level    -- 값 그대로.  BASIC 레인 전용(처치 경험치 지급·공격 피해 백분율). 둘레에 보이는 레벨은 전투 칸의 사본(ApplyLevelStats)
class Player final : public Unit
{
public:
    using SPtr = std::shared_ptr<Player>;

    // **모델의 시작 상태는 전부 여기로 들어온다.** 값은 W2ZEnterZone 이 실어 온 것이고
    // (Packet/WorldPackets.h), 각 모델이 자기 생성자에서 그것만 받는다. 빈 모델을 만들어
    // 두고 나중에 채우는 경로는 두지 않는다(그 사이에 읽으면 없는 것으로 보인다).
    //
    // classSpec: 직업 수치(classes.csv 한 줄, 입장 패킷의 직업으로 존이 고른다). 값으로 들고 있어 표보다 오래 살아도 된다.
    // **기본 인자가 없다** -- 새로 Player 를 만드는 경로가 직업을 빠뜨리면 컴파일 오류다(조용히 다른 수치로 들어가지 않게, 리뷰 C1-06).
    // 테이블 없이 세우는 테스트는 Tests/TestClasses.h 의 수치를 명시해 넘긴다.
    // level: 레벨·경험치와 레벨 표(levels.csv). 최대 HP 는 직업 HP x 그 레벨의 hp_pct 다(Docs/levels.html). 직업처럼 기본 인자가 없다.
    Player(Core::SessionHolder& worldLink, const Core::SessionId clientSessionId,
           const Common::PlayerId playerId, const Common::ZoneId zoneId,
           const float x, const float y,
           std::shared_ptr<MailModel::RwLocked> mailBox,
           const std::vector<Common::CurrencyInfo>& currencies,
           std::vector<Common::ItemInfo>&& items,
           const ClassSpec& classSpec,
           const LevelModel& level);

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

    [[nodiscard]] const std::shared_ptr<MailModel::RwLocked>& GetMailBox() const noexcept
    {
        return _mailBox;
    }

    // 가변 참조라 const 를 못 붙인다(Get 계열은 const 가 원칙인데 그 예외다).
    [[nodiscard]] CurrencyModel& GetWallet() noexcept { return _wallet; }
    [[nodiscard]] const CurrencyModel& GetWallet() const noexcept { return _wallet; }

    [[nodiscard]] BagModel::RwLocked& GetBag() noexcept { return _bag; }
    [[nodiscard]] const BagModel::RwLocked& GetBag() const noexcept { return _bag; }

    // **BASIC 레인 전용**(지갑과 같다). 가변 참조는 경험치 지급(PlayerLevel)과 되돌리기만 쓴다.
    [[nodiscard]] LevelModel& GetLevel() noexcept { return _level; }
    [[nodiscard]] const LevelModel& GetLevel() const noexcept { return _level; }

    // 지금 레벨의 최대 HP(직업 HP x hp_pct).
    [[nodiscard]] int32_t MaxHpForLevel() const noexcept { return _level.Spec().ScaleHp(_classSpec.maxHp); }

    // 지금 레벨을 전투 칸에 옮긴다(최대 HP·둘레에 보이는 레벨). **BASIC 레인**, 전투 칸 잠금 한 줄. healToFull 은 레벨 업(살아 있으면
    // 가득), 아니면 되돌리기(넘치는 HP 만 자름) -- CombatComponent::ApplyLevel. 바꾼 뒤 HP 를 돌려준다.
    CombatComponent::HpView ApplyLevelStats(const bool healToFull);

    // **패킷은 존이 여기로 내려보낸다**(Zone::Handle). 자기 것을 처리하고, 세계를 만지는
    // 일(브로드캐스트, 전송)은 zone 으로 되돌려 올린다 -- 그래서 zone 을 인자로 받는다.
    void Handle(Zone& zone, const PacketId packetId, const std::span<const byte> payload);

    // **TICK 레인에서 다른 플레이어와 동시에 불린다.** 자기 것만 만진다.
    void Tick(const UnitTickContext& context) override;

    // **여기가 역연산을 아는 유일한 자리다.** UoW 는 모델 목록을 들고 있지 않고, 되돌리는
    // 방법은 그 모델을 가진 이 클래스만 안다.
    void RollbackUoW(const ZoneUnitOfWork& unitOfWork) noexcept override;

private:
    // 만료된 우편을 지운다. 지울 것이 있을 때만 불린다.
    void TickMail(const UnitTickContext& context, ZoneUnitOfWork& unitOfWork);

    // 우편 만료를 실패로 보고 다음 시도를 미룬다(연속 실패마다 두 배, 상한 kMailRetryMaxSec). 성공하면 Tick 이 푼다.
    void PostponeMailExpiry(int64_t nowUt) noexcept;

    static constexpr int64_t kMailRetryMaxSec = 60;

    // 존마다 World 연결이 하나라, 같은 존의 플레이어는 모두 같은 링크를 가리킨다.
    Core::SessionHolder& _worldLink;

    const Core::SessionId _clientSessionId;
    const ClassSpec _classSpec;

    std::shared_ptr<MailModel::RwLocked> _mailBox;
    CurrencyModel _wallet;
    BagModel::RwLocked _bag;
    LevelModel _level;

    // 우편 만료 다시 시도(3차 리뷰 C1-02). 이 플레이어의 Tick 만 읽고 쓴다(한 유닛의 틱은 한 번에 한 스레드) -- 잠그지 않는다.
    int64_t _mailRetryUt{};     // 이 시각(초) 전에는 만료를 보지 않는다. 0 = 미루지 않음
    uint32_t _mailFailures{};   // 연속 실패 수
};
