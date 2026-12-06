#include "pch.h"
#include "Player/Player.h"

#include "Player/PlayerTask.h"
#include "Player/PlayerStreamHandler.h"
#include "Task/ZoneUnitOfWork.h"
#include "Zone/Zone.h"

#include "Server/Common/Src/ContentLimit.h"
#include "Server/Common/Src/ErrorCode.h"
#include "Server/Common/Src/TaskKind.h"

Player::Player(Core::SessionHolder& worldLink, const Core::SessionId clientSessionId,
               const Common::PlayerId playerId, const Common::ZoneId zoneId,
               const float x, const float y,
               std::shared_ptr<MailModel::RwLocked> mailBox,
               const std::vector<Common::CurrencyInfo>& currencies,
               std::vector<Common::ItemInfo>&& items,
               const ClassSpec& classSpec,
               const LevelModel& level)
    : Unit(Common::UnitId{playerId.Value()}, Unit::EType::Player, zoneId, x, y)
    , _worldLink(worldLink)
    , _clientSessionId(clientSessionId)
    , _classSpec(classSpec)
    , _mailBox(std::move(mailBox))
    , _wallet(currencies)
    , _bag(std::move(items))
    , _level(level)
{
    // 최대 HP 는 직업 HP x 레벨 백분율. 죽은 지 정해진 시간이 지나면 그 자리에서 스스로 일어난다. 둘레에 보이는 레벨도 전투 칸에 둔다.
    AddComponent<CombatComponent>(MaxHpForLevel(), std::chrono::milliseconds{Common::kPlayerRespawnMs}, false, _level.Get().level);
}

CombatComponent::HpView Player::ApplyLevelStats(const bool healToFull)
{
    const auto maxHp = MaxHpForLevel();
    const auto level = _level.Get().level;
    return Get<CombatComponent>().WLock()->ApplyLevel(level, maxHp, healToFull);
}

void Player::Handle(Zone& zone, const PacketId packetId, const std::span<const byte> payload)
{
    PlayerStreamHandler::Dispatch(PlayerContext{*this, zone, packetId, payload}, packetId, payload);
}

void Player::Tick(const UnitTickContext& context)
{
    // 칸(이동·전투)을 먼저 돌린다. 아래는 칸이 아닌 콘텐츠 모델의 일이다.
    Unit::Tick(context);

    // 모델마다 "이번 틱에 할 일이 있나"를 먼저 묻는다. 하나도 없으면 UoW 를 열지 않는다 --
    // UoW 는 열 때마다 RUID 를 하나 태우는데, 할 일이 없는 틱이 압도적으로 많다.
    // **모델이 늘면 여기에 한 줄, 아래에 한 줄이다.**
    // 우편 만료가 실패해 미뤄 둔 동안(_mailRetryUt 전)은 묻지도 않는다(아래 PostponeMailExpiry).
    const bool mailExpired = _mailBox != nullptr && context.nowUt >= _mailRetryUt && (*_mailBox)->HasExpired(context.nowUt);
    if (!mailExpired)
    {
        return;
    }

    // 한 틱의 변경 전부가 한 트랜잭션이다. 클라이언트가 요청한 것이 아니라 서버가 스스로
    // 만든 변경이라 요청 패킷이 없는 쪽 생성자를 쓴다.
    ZoneUnitOfWork unitOfWork(this);
    if (unitOfWork.IsFrozen())
    {
        // 존 이동·퇴장이 시작됐다. 만료는 다음에 들어갈 존이 이어서 한다.
        return;
    }

    if (mailExpired)
    {
        // **실패하면 되돌린 우편이 다음 틱에도 만료라 50ms 마다 같은 실패를 되풀이한다**(3차 리뷰 C1-02, ZoneFlowMailExpireTest).
        // 그래서 먼저 미뤄 두고 성공했을 때만 푼다 -- 예외로 빠져도(소멸자가 되돌린다) 미룬 것이 남는다.
        PostponeMailExpiry(context.nowUt);
        TickMail(context, unitOfWork);
        if (!unitOfWork.HasError())
        {
            _mailFailures = 0;
            _mailRetryUt = 0;
        }
    }
}

void Player::PostponeMailExpiry(const int64_t nowUt) noexcept
{
    // 연속 실패 n 번째면 2^(n-1)초 뒤(1, 2, 4 ... 상한 kMailRetryMaxSec). 실패 로그(ZoneUnitOfWork 소멸자 Warning)도 이 간격으로만 남는다.
    const auto delaySec = std::min<int64_t>(int64_t{1} << std::min<uint32_t>(_mailFailures, 6), kMailRetryMaxSec);
    _mailRetryUt = nowUt + delaySec;
    ++_mailFailures;
}

void Player::TickMail(const UnitTickContext& context, ZoneUnitOfWork& unitOfWork)
{
    // **한 틱에 지우는 통 수를 끊는다.** 삭제 태스크는 지워진 우편 전체(제목·본문)를 싣기
    // 때문에, 한꺼번에 담으면 몇 통만으로 프레임 상한을 넘어 World 보고와 클라이언트 통지가
    // 버려진다(ContentLimit.h). 남은 것은 다음 틱에도 만료 상태라 거기서 이어서 지운다.
    //
    // 조회와 삭제는 RemoveExpiredMails 안에서 같은 잠금으로 한다(그 주석).
    // 알려진 경합(설계 한계): 이 잠금은 모델 변경까지만 지키고, 변경 스트림은 UnitOfWork
    // 소멸자가 잠금을 놓은 뒤 보낸다. BASIC 이 같은 우편을 막 추가한 직후라면 World 가 추가보다
    // 삭제를 먼저 받아 삭제 스트림을 거절할 수 있다. 다음 입장 때 그 우편이 다시 실려 와
    // 곧바로 만료되므로 영구적으로 갈라지지는 않는다. 유효 기간 하한(1초)이 이 창을 좁힌다.
    auto errorCode = _mailBox->WLock()->RemoveExpiredMails(context.nowUt, Common::kMaxMailTasksPerUnitOfWork, unitOfWork);
    if (errorCode == EErrorCode::Success && context.zone != nullptr)
    {
        errorCode = context.zone->NotifyMailExpireForTest(GetUnitId());   // 테스트 훅(제품은 빈 함수 검사 한 번)
    }
    if (errorCode != EErrorCode::Success)
    {
        unitOfWork.SetError(errorCode);
    }
}

void Player::RollbackUoW(const ZoneUnitOfWork& unitOfWork) noexcept
{
    try
    {
        // 되돌리는 과정에서 쌓이는 태스크를 받아 버리는 통. 이게 없으면 모델의 정상 함수를
        // 재사용할 수 없다 -- 되돌리려고 부른 RemoveMail이 또 태스크를 남기기 때문이다.
        Core::RollbackUnitOfWork sink;

        const auto& tasks = unitOfWork.GetTasks();
        for (auto it = tasks.rbegin(); it != tasks.rend(); ++it)
        {
            const auto& task = **it;

            // **여기가 역연산을 아는 유일한 자리다.** 되돌리기는 "정상 함수를 반대로 한 번"
            // 부르는 것이고, 무엇을 넣을지는 Paired의 New/Prev가 알려준다.
            switch (static_cast<Common::ETaskType>(task.Kind()))
            {
            case Common::ETaskType::MailAdd:
                {
                    if (_mailBox == nullptr)
                    {
                        break;
                    }
                    // 추가를 되돌리는 건 삭제다. New의 mailId를 지운다.
                    const auto& info = static_cast<const AddMailTask&>(task).Info().New();
                    if (const auto errorCode = _mailBox->WLock()->RemoveMail(info.mailId, sink, false);
                        errorCode != EErrorCode::Success)
                    {
                        LOG.Error(ELogCategory::Zone, "우편 추가 롤백 실패 -- 메모리와 DB가 어긋난다")
                            .KV("MailId", info.mailId).KV("ErrorCode", static_cast<int32_t>(errorCode));
                    }
                }
                break;

            case Common::ETaskType::MailDel:
                {
                    if (_mailBox == nullptr)
                    {
                        break;
                    }
                    // 삭제를 되돌리려면 mailId까지 그대로 복원해야 해서 AddMail(서버가 id를
                    // 새로 배정)이 아니라 InsertMail(id 지정)을 쓴다. Prev가 지워진 원본이다.
                    const auto& info = static_cast<const RemoveMailTask&>(task).Info().Prev();
                    if (const auto errorCode = _mailBox->WLock()->InsertMail(info, sink);
                        errorCode != EErrorCode::Success)
                    {
                        LOG.Error(ELogCategory::Zone, "우편 삭제 롤백 실패 -- 지워진 우편이 되살아나지 못했다")
                            .KV("MailId", info.mailId).KV("ErrorCode", static_cast<int32_t>(errorCode));
                    }
                }
                break;

            case Common::ETaskType::CurrencyUpdate:
                {
                    // Prev를 그대로 되돌린다. 검증할 게 없어서(이전 값은 방금까지 유효했던
                    // 값이다) 실패할 수 없고, 그게 값 복원 방식을 고른 이유다.
                    const auto& currencyTask = static_cast<const CurrencyTask&>(task);
                    const auto prevValue = currencyTask.Value().Prev();
                    if (const auto errorCode = _wallet.SetCurrency(currencyTask.Type(), prevValue, sink);
                        errorCode != EErrorCode::Success)
                    {
                        LOG.Error(ELogCategory::Zone, "재화 롤백 실패 -- 메모리와 DB가 어긋난다")
                            .KV("CurrencyType", static_cast<uint32_t>(currencyTask.Type()))
                            .KV("PrevValue", prevValue).KV("ErrorCode", static_cast<int32_t>(errorCode));
                    }
                }
                break;

            case Common::ETaskType::ItemAdd:
                {
                    // 새 묶음을 되돌리는 건 그 묶음을 지우는 것이다.
                    const auto& info = static_cast<const AddItemTask&>(task).Info().New();
                    if (const auto errorCode = _bag.WLock()->RemoveStack(info.itemId, sink);
                        errorCode != EErrorCode::Success)
                    {
                        LOG.Error(ELogCategory::Zone, "아이템 추가 롤백 실패 -- 메모리와 DB가 어긋난다")
                            .KV("ItemId", info.itemId).KV("ErrorCode", static_cast<int32_t>(errorCode));
                    }
                }
                break;

            case Common::ETaskType::ItemCount:
                {
                    // 개수는 재화처럼 이전 값을 그대로 되돌린다.
                    const auto& countTask = static_cast<const ItemCountTask&>(task);
                    if (const auto errorCode = _bag.WLock()->SetCount(countTask.ItemId(), countTask.Count().Prev(), sink);
                        errorCode != EErrorCode::Success)
                    {
                        LOG.Error(ELogCategory::Zone, "아이템 개수 롤백 실패 -- 메모리와 DB가 어긋난다")
                            .KV("ItemId", countTask.ItemId()).KV("ErrorCode", static_cast<int32_t>(errorCode));
                    }
                }
                break;

            case Common::ETaskType::LevelUpdate:
                {
                    // 이전 레벨·경험치를 그대로 되돌리고, 전투 칸(최대 HP·보이는 레벨)도 그 레벨로 되돌린다. 레벨 업으로 가득 채운 HP 는
                    // 되돌리지 않고 새 최대 HP 를 넘는 만큼만 자른다(CombatComponent::ApplyLevel 의 현재 HP 규칙).
                    _level.SetLevel(static_cast<const LevelTask&>(task).Info().Prev(), sink);
                    (void)ApplyLevelStats(false);
                }
                break;

            case Common::ETaskType::None:
            default:
                LOG.Error(ELogCategory::Zone, "되돌릴 줄 모르는 태스크 -- 메모리와 DB가 어긋난다")
                    .KV("TaskKind", task.Kind());
                break;
            }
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
