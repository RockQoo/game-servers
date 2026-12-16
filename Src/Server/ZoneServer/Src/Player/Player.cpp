#include "pch.h"
#include "Player/Player.h"

#include "Player/PlayerContents.h"
#include "Player/PlayerStreamHandler.h"
#include "Task/ZoneUnitOfWork.h"

#include "Server/Common/Src/Combat.h"
#include "Server/Common/Src/LevelInfo.h"

Player::Player(Core::SessionHolder& worldLink, const ClientRoute route,
               const Common::PlayerId playerId, const Common::ZoneId zoneId,
               const float x, const float y,
               const ClassSpec& classSpec)
    : Unit(Common::UnitId{playerId.Value()}, Unit::EType::Player, zoneId, x, y)
    , _worldLink(worldLink)
    , _route(route)
    , _classSpec(classSpec)
{
    // 시작 레벨로 세운다: 저장된 레벨은 PlayerLevel::Init 이 TryAddUnit 전에 옮긴다.
    AddComponent<CombatComponent>(_classSpec.maxHp, std::chrono::milliseconds{Common::kPlayerRespawnMs}, false,
                                  Common::kStartLevel.level, _classSpec.maxMp,
                                  CombatComponent::Regen{.hp = _classSpec.hpRegen, .mp = _classSpec.mpRegen});
}

void Player::Handle(Zone& zone, const PacketId packetId, const std::span<const byte> payloadBytes,
                    const std::chrono::steady_clock::time_point receivedAt)
{
    PlayerStreamHandler::Dispatch(PlayerContext{*this, zone, packetId, payloadBytes, receivedAt}, packetId,
                                  payloadBytes);
}

Player::EChatGate Player::TakeChatToken(const std::chrono::steady_clock::time_point now, const int64_t ratePerSec,
                                        const int64_t burst) noexcept
{
    const auto cap = static_cast<double>(burst);
    if (_chatTokens < 0.0)
    {
        _chatTokens = cap;
    }
    else if (now > _chatRefilledAt)
    {
        const double elapsedSec = std::chrono::duration<double>(now - _chatRefilledAt).count();
        _chatTokens = std::min(cap, _chatTokens + static_cast<double>(ratePerSec) * elapsedSec);
    }
    _chatRefilledAt = std::max(_chatRefilledAt, now);

    if (_chatTokens >= 1.0)
    {
        _chatTokens -= 1.0;
        _isChatDropping = false;
        return EChatGate::Allowed;
    }
    return std::exchange(_isChatDropping, true) ? EChatGate::Dropped : EChatGate::DroppedFirst;
}

Common::UnitAppearInfo Player::Describe() const
{
    auto info = Unit::Describe();
    info.botKind = _botKind;
    info.botState = GetBotState();
    return info;
}

void Player::Tick(const UnitTickContext& context)
{
    Unit::Tick(context);
    PlayerContents::Tick(*this, context);
}

void Player::RollbackUoW(const ZoneUnitOfWork& unitOfWork) noexcept
{
    try
    {
        // 되돌리며 정상 함수(RemoveMail 등)가 남기는 태스크를 받아 버리는 통이다.
        Core::RollbackUnitOfWork sink;

        // 역순: 나중 변경부터 되돌려야 중간 상태를 거치지 않는다.
        const auto& tasks = unitOfWork.GetTasks();
        for (auto it = tasks.rbegin(); it != tasks.rend(); ++it)
        {
            PlayerContents::Rollback(*this, **it, sink);
        }
    }
    catch (...)
    {
        // 롤백은 실패하지 않는다는 전제가 깨졌다(롤백 경로에 검증이 들어갔다는 뜻). 복구하면 더 나빠져 드러내기만 한다.
        Core::LogCaughtException(ELogCategory::Zone, "롤백 중 예외 -- 메모리와 DB가 어긋난다", "롤백 중 알 수 없는 예외",
                                 [&](auto& line) { line.KV("UnitId", GetUnitId()); });
    }
}
