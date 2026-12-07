#pragma once

#include "Player/PlayerModel.h"

#include "Server/Common/Src/ErrorCode.h"
#include "Server/Common/Src/Ids.h"
#include "Server/Common/Src/MailInfo.h"

namespace Core
{
    class UnitOfWork;
}

// 태스크 종류와 본문 모양은 Shared/Schema/task.yml -> Gen/Task.h 의 Common::MailAddTask·MailDelTask(본문 = MailInfo New + Prev)가
// 정하고, 이 모델은 UnitOfWork::AddTask<그 타입>(next, prev) 만 부른다. Zone에서 기록하고 World가 DB에 반영하고 클라이언트가
// 자기 메모리에 적용하는, 세 프로세스가 공유하는 값이라 ZoneServer 안에 둘 수 없다.

// 플레이어 한 명의 우편함. 상태를 직접 바꾸고 끝내지 않고, 바뀐 내용을 Core::UnitOfWork에
// 태스크로 기록만 한다(Unit-of-Work) -- 실제 World 전송은 UnitOfWork가 스코프를 벗어날 때
// 한 번에 처리한다. 평소(BASIC 레인의 클라이언트 요청)와 만료 삭제(존 틱의 PlayerMail::Tick)가
// 서로 다른 스레드에서 같은 인스턴스를 건드린다. Player 의 모델 칸(EPlayerModel::Mail)이 이 클래스를
// Core::RwLocked<MailModel> 로 감싸서 보관한다 -- MailModel 자신은 락을 전혀 모른다.
class MailModel
{
public:
    static constexpr EPlayerModel kSlot = EPlayerModel::Mail;
    static constexpr bool kLocked = true;   // BASIC 요청 + TICK 만료, 두 레인이 만진다

    // **시작 상태는 생성자로만 들어온다.** W2ZEnterZone이 실어 보낸(= World 캐시의) 우편을
    // 그대로 받는다. 존은 DB를 직접 읽지 않으므로 이 경로가 우편함의 유일한 시작점이다.
    //
    // 예전에는 빈 모델을 만든 뒤 Seed()로 채웠는데, 그러면 "아직 안 채워진 우편함"이 잠깐
    // 존재하고 그 사이에 만료 틱이 돌면 빈 것으로 보인다. 생성자로 받으면 그 틈이 없다.
    //
    // **InsertMail이 아니라 생성자인 이유**: InsertMail은 UnitOfWork에 태스크를 남긴다.
    // 적재는 "변경"이 아니라 시작 상태라, 그 경로로 넣으면 방금 받은 것을 도로 DB에 쓰고
    // 클라이언트에도 "우편이 추가됐다"고 통지하게 된다.
    //
    // 목록을 가져간다(&&). 실수로 복사해서 넘기면 컴파일이 막혀 복사가 호출부에 드러난다.
    explicit MailModel(std::vector<Common::MailInfo>&& initial);

    // 실패는 반환값으로 알린다 -- SetError는 호출부가 부른다. 배정된 mailId는 반환하지 않는다: 클라이언트는 MailAdd 태스크를 그대로
    // 받아 적용하므로 그 안에 이미 들어 있다.
    // 우편은 우편함과 롤백 기록(MailAddTask)이 한 벌씩 가지므로 복사 한 번은 피할 수 없다. 받은 것은 기록으로 옮긴다.
    // maxCount 는 우편함 통 수 상한(zone.cfg mail.max_count, 호출부가 Zone::GetLimits 에서 꺼내 준다).
    [[nodiscard]] EErrorCode AddMail(Common::MailInfo&& info, const size_t maxCount, Core::UnitOfWork& unitOfWork);

    // mailId를 서버가 배정하지 않고 **주어진 값 그대로** 되살린다. 삭제를 되돌릴 때
    // (PlayerMail::Rollback 의 MailDelTask) 쓰고, 나중에 DB에서 우편함을 불러올 때도 이 경로를 쓴다 --
    // AddMail은 id를 새로 배정해버려서 원래 id를 복원할 수 없다.
    // 원본이 롤백 기록 안의 const 값이라 const& 로 받고, 우편함과 새 기록에 한 벌씩 복사한다.
    [[nodiscard]] EErrorCode InsertMail(const Common::MailInfo& info, Core::UnitOfWork& unitOfWork);

    [[nodiscard]] EErrorCode RemoveMail(const Common::MailId mailId, Core::UnitOfWork& unitOfWork,
                                     const bool isTimeout);

    // 만료된 우편을 최대 maxCount 통 지운다(만료 틱). 남은 것은 다음 부를 때 이어서 지운다. 만료된 것이 없으면 Success.
    // 조회와 삭제가 이 함수 안이라 호출부가 잡은 쓰기 잠금 한 번으로 끝난다. 다음 만기는 끝에서 한 번 다시 계산한다.
    // 찾은 반복자에서 바로 꺼내므로 지금은 실패할 길이 없어 늘 Success다. 반환형은 다른 변경 함수와 같은 모양으로 둔다
    // (실패가 생기면 SetError는 호출부가 부른다).
    [[nodiscard]] EErrorCode RemoveExpiredMails(const int64_t nowUt, const size_t maxCount, Core::UnitOfWork& unitOfWork);

    [[nodiscard]] size_t Count() const noexcept { return _mails.size(); }

    [[nodiscard]] bool Contains(const Common::MailId mailId) const { return _mails.contains(mailId); }

    // 우편 전부를 최신(mailId 큰 것)부터. 입장 스냅샷(Z2CPlayerSnapshot)이 쓴다.
    [[nodiscard]] std::vector<Common::MailInfo> Snapshot() const;

    // **틱이 매번 먼저 묻는 값이다.** 만기를 그때그때 훑으면 접속자 수 x 통 수 x 틱레이트
    // 만큼 비교가 도는데, 가장 이른 만기 하나만 들고 있으면 대부분의 틱이 읽기 잠금 한 번과
    // 비교 한 번으로 끝난다. 통이 늘거나 줄 때만 갱신한다.
    [[nodiscard]] bool HasExpired(const int64_t nowUt) const noexcept
    {
        return nowUt >= _nextExpireUt;
    }

    // ── 만료 다시 시도(3차 리뷰 C1-02) ── 만료 틱(PlayerMail::Tick)만 읽고 쓴다. 우편의 일이라 우편함이 든다.

    // 만료를 지금 볼 때인가. 만료가 실패해 미뤄 둔 동안(PostponeExpiry)은 만료된 우편이 있어도 false -- 틱이 매번 먼저 묻는 값이라
    // 묶어 읽기 한 번(읽기 잠금 한 번)으로 끝난다.
    [[nodiscard]] bool IsExpiryDue(const int64_t nowUt) const noexcept
    {
        return nowUt >= _expiryRetryUt && HasExpired(nowUt);
    }

    // 만료 틱의 묶음 함수(쓰기 잠금 한 번, 리뷰 C1-04): **먼저 다음 시도를 미루고**(PostponeExpiry) 만료된 우편을 지운다(RemoveExpiredMails).
    // 미뤄 둔 채 돌아오므로 그 뒤 실패·예외로 작업이 되돌려져도 미룬 것이 남는다 -- 되돌린 우편을 다음 틱에 또 지우다 실패하지 않는다.
    // 작업 단위까지 성공했을 때만 호출부가 ClearExpiryRetry 로 푼다(성공 판정은 작업 단위 소멸자에서 나므로 ZoneUnitOfWork::OnCommitted 로, 잠금 밖이다).
    [[nodiscard]] EErrorCode PostponeAndRemoveExpiredMails(const int64_t nowUt, const size_t maxCount, Core::UnitOfWork& unitOfWork);

    void ClearExpiryRetry() noexcept
    {
        _expiryFailures = 0;
        _expiryRetryUt = 0;
    }

private:
    using MailMap = std::unordered_map<Common::MailId, Common::MailInfo>;

    // 맵에서 빼서 삭제 태스크로 옮기고 지운 통의 만기를 돌려준다. 다음 만기는 다시 계산하지 않는다(호출부가 한다).
    int64_t EraseToTask(const MailMap::iterator it, Core::UnitOfWork& unitOfWork);

    // 통이 지워질 때만 전체를 다시 훑는다 -- 지워진 것이 마침 가장 이른 만기였을 수 있다.
    void RecomputeNextExpireUt() noexcept;

    // 만료를 실패로 보고 다음 시도를 미룬다(연속 실패 n 번째면 2^(n-1)초 뒤, 상한 kExpiryRetryMaxSec). 성공하면 ClearExpiryRetry 로 푼다.
    void PostponeExpiry(const int64_t nowUt) noexcept;

    MailMap _mails;

    // 우편함이 비면 "영원히 안 온다"로 둔다.
    static constexpr int64_t kNoExpire = std::numeric_limits<int64_t>::max();
    int64_t _nextExpireUt{kNoExpire};

    static constexpr int64_t kExpiryRetryMaxSec = 60;
    int64_t _expiryRetryUt{};     // 이 시각(초) 전에는 만료를 보지 않는다. 0 = 미루지 않음
    uint32_t _expiryFailures{};   // 연속 실패 수
};
