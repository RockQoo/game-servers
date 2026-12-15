#pragma once

#include "Player/PlayerModel.h"

#include "Server/Common/Gen/Error.h"
#include "Server/Common/Src/Ids.h"
#include "Server/Common/Gen/Info.h"

namespace Core
{
    class UnitOfWork;
}

// 바꾼 내용을 UnitOfWork 에 태스크로 기록만 한다(태스크 모양은 task.yml: Zone·World·클라이언트가 같이 쓰는 값이라 ZoneServer 밖에 있다).
// 잠금은 모델 칸이 RwLocked 로 감싼다(kIsLocked) -- 이 클래스는 잠금을 모른다.
class MailModel
{
public:
    static constexpr EPlayerModel kSlot = EPlayerModel::Mail;
    // BASIC 요청 + TICK 만료, 두 레인이 만진다
    static constexpr bool kIsLocked = true;

    // 시작 상태는 생성자로만 받는다: InsertMail 로 넣으면 태스크가 남아 방금 받은 우편을 도로 DB 에 쓰고 클라이언트에 추가로 통지한다.
    explicit MailModel(std::vector<Common::MailInfo>&& initialMails);

    // 실패는 반환값으로만 알린다(SetError 는 호출부). maxCount = zone.cfg mail.max_count.
    [[nodiscard]] EErrorCode AddMail(Common::MailInfo&& info, const size_t maxCount, Core::UnitOfWork& unitOfWork);

    // 삭제를 되돌릴 때 원래 mailId 그대로 되살린다(AddMail 은 id 를 새로 배정한다). 상한을 보지 않는다(MailModel.cpp).
    [[nodiscard]] EErrorCode InsertMail(const Common::MailInfo& info, Core::UnitOfWork& unitOfWork);

    [[nodiscard]] EErrorCode RemoveMail(const Common::MailId mailId, Core::UnitOfWork& unitOfWork,
                                     const bool isTimeout);

    // 조회와 삭제가 이 함수 안이라 호출부가 잡은 쓰기 잠금 한 번으로 끝난다(그 사이 BASIC 이 못 끼어든다). 남은 것은 다음에 이어 지운다.
    // 지금은 늘 Success 지만 반환형은 다른 변경 함수와 같은 모양으로 둔다.
    [[nodiscard]] EErrorCode RemoveExpiredMails(const int64_t nowUt, const size_t maxCount,
                                                Core::UnitOfWork& unitOfWork);

    [[nodiscard]] size_t Count() const noexcept { return _mails.size(); }

    [[nodiscard]] bool Contains(const Common::MailId mailId) const { return _mails.contains(mailId); }

    [[nodiscard]] std::vector<Common::MailInfo> Snapshot() const;

    // 틱이 매번 묻는 값이라 가장 이른 만기 하나만 들어 비교 한 번으로 끝낸다(매번 훑으면 접속자 x 통 수 x 틱레이트).
    [[nodiscard]] bool HasExpired(const int64_t nowUt) const noexcept
    {
        return nowUt >= _nextExpireUt;
    }

    // ── 만료 다시 시도 ── 만료 틱(PlayerMail::Tick)만 읽고 쓴다.

    // 만료가 실패해 미뤄 둔 동안은 만료된 우편이 있어도 false.
    [[nodiscard]] bool IsExpiryDue(const int64_t nowUt) const noexcept
    {
        return nowUt >= _expiryRetryUt && HasExpired(nowUt);
    }

    // 먼저 미루고 지운다: 그 뒤 작업이 되돌려져도 미룬 것이 남아 되돌린 우편을 다음 틱에 또 지우다 실패하지 않는다.
    // 전제: 작업 단위가 성공했을 때만 호출부가 ZoneUnitOfWork::OnCommitted 에서 ClearExpiryRetry 로 푼다(성공은 소멸자에서 정해진다).
    [[nodiscard]] EErrorCode PostponeAndRemoveExpiredMails(const int64_t nowUt, const size_t maxCount,
                                                           Core::UnitOfWork& unitOfWork);

    void ClearExpiryRetry() noexcept
    {
        _expiryFailures = 0;
        _expiryRetryUt = 0;
    }

private:
    using MailMap = std::unordered_map<Common::MailId, Common::MailInfo>;

    // 다음 만기는 다시 계산하지 않는다(호출부가 한다).
    int64_t EraseToTask(const MailMap::iterator it, Core::UnitOfWork& unitOfWork);

    void RecomputeNextExpireUt() noexcept;

    void PostponeExpiry(const int64_t nowUt) noexcept;

    MailMap _mails;

    static constexpr int64_t kNoExpire = std::numeric_limits<int64_t>::max();
    int64_t _nextExpireUt{kNoExpire};

    static constexpr int64_t kExpiryRetryMaxSec = 60;
    // 이 시각(초) 전에는 만료를 보지 않는다. 0 = 미루지 않음
    int64_t _expiryRetryUt{};
    uint32_t _expiryFailures{};
};
