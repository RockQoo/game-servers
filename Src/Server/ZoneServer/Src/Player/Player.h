#pragma once

#include "Player/ClassSpec.h"
#include "Player/PlayerModel.h"
#include "Unit/Unit.h"

#include "Server/Core/Src/Network/SessionHolder.h"
#include "Server/Common/Src/PacketId.h"
#include "Server/Common/Gen/Bot.h"

class Zone;
class ZoneUnitOfWork;

// Player 는 콘텐츠를 모른다: 모델 칸만 들고, 채우기·틱·되돌리기·스냅샷은 콘텐츠 파일이, 부르는 차례는 PlayerContents 가 정한다.
// 모델의 접근 레인(새 모델을 붙이면 한 줄 먼저 적는다). kLocked 가 아닌 모델은 그 사람 BASIC 레인 전용이고, 다른 레인이 만지게 되면 kLocked 를 적는다:
//   Mail kLocked(BASIC 요청 + TICK 만료) / Currency·Bag·Level BASIC 전용(둘레에 보이는 레벨은 전투 칸의 사본, PlayerLevel::ApplyLevelStats)
class Player final : public Unit
{
public:
    using SPtr = std::shared_ptr<Player>;
    using WPtr = std::weak_ptr<Player>;

    // 전제: 콘텐츠 칸은 PlayerContents::Init 이 AddUnit 전에 채운다(칸이 빈 Player 를 다른 레인이 볼 길이 없게). 저장된 레벨의 전투 칸 반영도 그때다.
    // classSpec 에 기본 인자를 두지 않는다: 직업을 빠뜨린 경로가 조용히 다른 수치로 들어가지 않고 컴파일 오류가 되게.
    Player(Core::SessionHolder& worldLink, const ClientRoute route,
           const Common::PlayerId playerId, const Common::ZoneId zoneId,
           const float x, const float y,
           const ClassSpec& classSpec);

    [[nodiscard]] Common::PlayerId GetPlayerId() const noexcept
    {
        // 따로 들지 않는다: 갈리면 DB 키와 레인 주인이 어긋난다.
        return Common::PlayerId{GetUnitId().Value()};
    }

    // 만든 뒤 바뀌지 않아 잠금 없이 읽는다.
    [[nodiscard]] const ClassSpec& GetClassSpec() const noexcept { return _classSpec; }

    [[nodiscard]] uint8_t GetVariant() const noexcept override { return std::to_underlying(_classSpec.classId); }

    // 전제: AddUnit 전에 한 번(입장 때 W2ZEnterZone::botKind). 그 뒤 바뀌지 않아 잠금 없이 읽는다.
    void SetBotKind(const Common::EBotKind kind) noexcept { _botKind = kind; }
    [[nodiscard]] Common::EBotKind GetBotKind() const noexcept { return _botKind; }

    // 원자값인 이유: BASIC(상태 알림)이 쓰고 TICK(출현 정보 Describe)이 읽는다.
    void SetBotState(const Common::EBotState state) noexcept { _botState.store(state, std::memory_order_relaxed); }
    [[nodiscard]] Common::EBotState GetBotState() const noexcept { return _botState.load(std::memory_order_relaxed); }

    // 버린 봇 상태 알림을 센다(그 사람 BASIC 레인 전용). 처음 한 번만 참: Warning 은 접속마다 한 번만 남긴다.
    [[nodiscard]] bool NoteRejectedBotState() noexcept { return ++_rejectedBotStates == 1; }
    [[nodiscard]] uint32_t GetRejectedBotStates() const noexcept { return _rejectedBotStates; }

    // 채팅 토큰(그 사람 BASIC 레인 전용, 잠금 없음): 초당 ratePerSec 개 쌓이고 burst 개에서 멈춘다. 처음은 가득 차 있다.
    // DroppedFirst 는 버리기가 이어지는 동안 처음 한 번이다(Warning 을 그때만 남겨 몰아 보내는 접속이 로그를 채우지 못하게).
    enum class EChatGate : uint8_t { Allowed, DroppedFirst, Dropped };
    [[nodiscard]] EChatGate TakeChatToken(std::chrono::steady_clock::time_point now, int64_t ratePerSec, int64_t burst) noexcept;

    [[nodiscard]] Common::UnitAppearInfo Describe() const override;

    [[nodiscard]] Core::SessionId GetClientSessionId() const noexcept override
    {
        return _route.clientSessionId;
    }

    [[nodiscard]] ClientRoute GetClientRoute() const noexcept override
    {
        return _route;
    }

    [[nodiscard]] Core::SessionHolder* GetWorldLink() const noexcept override
    {
        return &_worldLink;
    }

    // 없으면 아래 모델 Get 이 Unit 의 컴포넌트 Get 을 가린다(concept 가 달라 겹치지 않는다).
    using Unit::Get;

    // 전제: 콘텐츠 파일의 Init 에서만, AddUnit 전에 부른다. 그 뒤 칸 배열은 안 바뀌어 잠그지 않고 읽는다(Unit::AddComponent 와 같은 규칙).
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

    // kLocked 모델이면 RwLocked<T>&, 아니면 T&. 빈 칸은 없다(입장이 모든 Init 을 부른다) -- 비어 있으면 그 자리에서 멈춘다.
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

    // 세계를 만지는 일(브로드캐스트·전송)은 zone 으로 올려 보내므로 zone 을 받는다.
    void Handle(Zone& zone, const PacketId packetId, const std::span<const byte> payload,
                std::chrono::steady_clock::time_point receivedAt);

    // TICK 레인에서 다른 플레이어와 동시에 불린다: 자기 것만 만진다.
    void Tick(const UnitTickContext& context) override;

    void RollbackUoW(const ZoneUnitOfWork& unitOfWork) noexcept override;

private:
    // 칸 번호가 타입마다 하나라 static_cast 가 안전하다(모델 목록 static_assert, PlayerContents.cpp).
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

    Core::SessionHolder& _worldLink;

    const ClientRoute _route;
    const ClassSpec _classSpec;

    Common::EBotKind _botKind{Common::EBotKind::None};
    std::atomic<Common::EBotState> _botState{Common::EBotState::None};
    uint32_t _rejectedBotStates{0};

    double _chatTokens{-1.0};   // 음수 = 아직 안 씀(첫 호출에 가득 채운다)
    std::chrono::steady_clock::time_point _chatRefilledAt{};
    bool _chatDropping{false};

    std::array<IPlayerModelSlot::UPtr, kPlayerModelCount> _models{};
};
