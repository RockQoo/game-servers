#include "pch.h"
#include "Player/Player.h"

#include "Player/PlayerContents.h"
#include "Player/PlayerStreamHandler.h"
#include "Task/ZoneUnitOfWork.h"

#include "Server/Common/Src/Combat.h"
#include "Server/Common/Src/LevelInfo.h"

Player::Player(Core::SessionHolder& worldLink, const Core::SessionId clientSessionId,
               const Common::PlayerId playerId, const Common::ZoneId zoneId,
               const float x, const float y,
               const ClassSpec& classSpec)
    : Unit(Common::UnitId{playerId.Value()}, Unit::EType::Player, zoneId, x, y)
    , _worldLink(worldLink)
    , _clientSessionId(clientSessionId)
    , _classSpec(classSpec)
{
    // 죽은 지 정해진 시간이 지나면 그 자리에서 스스로 일어난다. 최대 HP·둘레에 보이는 레벨은 직업 HP·시작 레벨로 세우고,
    // 저장된 레벨은 PlayerLevel::Init 이 AddUnit 전에 옮긴다(최대 HP 는 직업 HP x 레벨 백분율).
    AddComponent<CombatComponent>(_classSpec.maxHp, std::chrono::milliseconds{Common::kPlayerRespawnMs}, false, Common::kStartLevel.level);
}

void Player::Handle(Zone& zone, const PacketId packetId, const std::span<const byte> payload)
{
    PlayerStreamHandler::Dispatch(PlayerContext{*this, zone, packetId, payload}, packetId, payload);
}

void Player::Tick(const UnitTickContext& context)
{
    // 칸(이동·전투)을 먼저 돌린다. 그 뒤는 칸이 아닌 콘텐츠의 일이다(한 틱에 작업 단위 하나, PlayerContents::Tick).
    Unit::Tick(context);
    PlayerContents::Tick(*this, context);
}

void Player::RollbackUoW(const ZoneUnitOfWork& unitOfWork) noexcept
{
    try
    {
        // 되돌리는 과정에서 쌓이는 태스크를 받아 버리는 통. 이게 없으면 모델의 정상 함수를
        // 재사용할 수 없다 -- 되돌리려고 부른 RemoveMail이 또 태스크를 남기기 때문이다.
        Core::RollbackUnitOfWork sink;

        // **역순으로 돈다** -- 나중에 일어난 변경부터 되돌려야 중간 상태를 거치지 않는다. 되돌리기는 "정상 함수를 반대로 한 번"
        // 부르는 것이고, 무엇을 넣을지는 Paired 의 New/Prev 가 알려준다. 태스크 종류의 분류(Common::CategoryOf)로 그 콘텐츠 파일이 받는다.
        const auto& tasks = unitOfWork.GetTasks();
        for (auto it = tasks.rbegin(); it != tasks.rend(); ++it)
        {
            PlayerContents::Rollback(*this, **it, sink);
        }
    }
    catch (const std::exception& ex)
    {
        // 롤백은 조금 전에 성공한 변경을 되돌리는 것뿐이라 실패할 수 없다는 전제다. 여기
        // 걸렸다면 그 전제가 깨진 것이고(모델이 롤백 경로에 새 검증을 넣었다는 뜻),
        // 복구를 시도해도 더 나빠지기만 하므로 드러내기만 한다.
        LOG.Error(ELogCategory::Zone, "롤백 중 예외 -- 메모리와 DB가 어긋난다")
            .KV("UnitId", GetUnitId()).KV("What", ex.what());
    }
    catch (...)
    {
        LOG.Error(ELogCategory::Zone, "롤백 중 알 수 없는 예외")
            .KV("UnitId", GetUnitId());
    }
}
