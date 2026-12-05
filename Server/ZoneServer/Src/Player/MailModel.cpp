#include "pch.h"
#include "Player/MailModel.h"

#include "Player/PlayerTask.h"

#include "Server/Core/Src/Task/UnitOfWork.h"
#include "Server/Common/Src/ContentLimit.h"

MailModel::MailModel(std::vector<Common::MailInfo>&& initial)
{
    for (auto& info : initial)
    {
        const auto mailId = info.mailId;
        _mails.insert_or_assign(mailId, std::move(info));
    }

    RecomputeNextExpireUt();
}

EErrorCode MailModel::AddMail(Common::MailInfo&& info, Core::UnitOfWork& unitOfWork)
{
    // **상한은 AddMail 에만 있다.** InsertMail(롤백/복원 경로)에 같은 검사를 넣으면
    // 상한에 걸린 상태에서 삭제를 되돌릴 때 "되돌려 넣을 자리가 없다"가 되어 롤백이
    // 실패한다 -- 롤백은 실패할 수 없다는 게 전제다.
    if (_mails.size() >= Common::kMaxMailCount)
    {
        return EErrorCode::MailBoxFull;
    }

    // 전역 유일이라 이미 있는 id가 나올 수 없다. 그래도 확인하는 건 **여기서 걸리면
    // 발급기가 고장 났다는 신호**이기 때문이다 -- 조용히 덮어쓰면 남의 우편이 사라진다.
    // 실패한 요청이 id를 하나 태우는 건 신경 쓰지 않는다(RUID는 ms당 4,096개다).
    const Common::MailId mailId{Core::Ruid::Create()};
    info.mailId = mailId;

    // 찾기와 넣기를 한 번에 한다. 이미 있으면 아무것도 바꾸지 않는다.
    if (!_mails.try_emplace(mailId, info).second)
    {
        return EErrorCode::MailAlreadyExists;
    }
    _nextExpireUt = std::min(_nextExpireUt, info.endUt);

    // **상태를 바꾼 뒤에만 기록한다**(불변 규칙) -- 태스크 목록이 곧 "실제로 적용된 변경"이어야
    // 역순 롤백이 정확해진다. 추가의 Prev 는 "없었다"라서 빈 MailInfo 다.
    unitOfWork.AddTask<AddMailTask>(std::move(info), Common::MailInfo{});

    return EErrorCode::Success;
}

EErrorCode MailModel::InsertMail(const Common::MailInfo& info, Core::UnitOfWork& unitOfWork)
{
    if (!_mails.try_emplace(info.mailId, info).second)
    {
        return EErrorCode::MailAlreadyExists;
    }

    _nextExpireUt = std::min(_nextExpireUt, info.endUt);
    unitOfWork.AddTask<AddMailTask>(info, Common::MailInfo{});

    return EErrorCode::Success;
}

EErrorCode MailModel::RemoveMail(const Common::MailId mailId, Core::UnitOfWork& unitOfWork, const bool /*isTimeout*/)
{
    const auto it = _mails.find(mailId);
    if (it == _mails.end())
    {
        return EErrorCode::MailNotFound;
    }

    // 지워진 원본을 통째로 실어둔다(Prev) -- 이게 없으면 삭제를 되돌릴 수 없다(제목/본문/기간이
    // 사라진 우편이 부활한다). 맵에서 빼면서 옮기므로 복사가 없다.
    auto removed = std::move(_mails.extract(it).mapped());

    // 지워진 것이 마침 가장 이른 만기였을 수 있다 -- 그러면 다음 만기를 다시 찾는다.
    if (removed.endUt <= _nextExpireUt)
    {
        RecomputeNextExpireUt();
    }
    unitOfWork.AddTask<RemoveMailTask>(Common::MailInfo{}, std::move(removed));

    return EErrorCode::Success;
}

std::vector<Common::MailId> MailModel::TakeExpiredMailIds(const int64_t nowUt) const
{
    std::vector<Common::MailId> expired;
    for (const auto& [mailId, info] : _mails)
    {
        if (info.endUt <= nowUt)
        {
            expired.push_back(mailId);
        }
    }
    return expired;
}

EErrorCode MailModel::RemoveExpiredMails(const int64_t nowUt, const size_t maxCount, Core::UnitOfWork& unitOfWork)
{
    // 조회(TakeExpiredMailIds)와 그 결과로 이어지는 삭제(RemoveMail) 사이에 BASIC 이
    // 끼어들면 "방금 있다고 한 우편이 없다"가 된다. 그래서 둘을 이 함수 하나로 묶어
    // 호출부가 잡은 쓰기 잠금 한 번 안에서 한다.
    const auto expiredIds = TakeExpiredMailIds(nowUt);

    // 비어 있으면 HasExpired 를 통과한 뒤 그 사이 BASIC 이 먼저 지운 것이다 -- 할 일이 없다.
    const auto removeCount = std::min(expiredIds.size(), maxCount);
    for (const auto mailId : expiredIds | std::views::take(static_cast<std::ptrdiff_t>(removeCount)))
    {
        // 방금 TakeExpiredMailIds가 알려준 id라 실패할 일이 없다 -- 그래도 반환값을 버리지
        // 않는 이유는, 실패했다면 조회와 삭제 사이에 누가 끼어들었다는 뜻이고(불변식이
        // 깨졌다는 신호) 조용히 넘기면 원인을 찾을 수 없기 때문이다.
        if (const auto errorCode = RemoveMail(mailId, unitOfWork, true); errorCode != EErrorCode::Success)
        {
            return errorCode;
        }
    }
    return EErrorCode::Success;
}

std::vector<Common::MailInfo> MailModel::Snapshot() const
{
    std::vector<Common::MailInfo> mails;
    mails.reserve(_mails.size());
    for (const auto& [mailId, info] : _mails)
    {
        mails.push_back(info);
    }
    // mailId 는 시각 기반 RUID 라 큰 것이 최신이다. 받는 쪽이 앞에서부터 잘라도 최신이 남는다.
    std::ranges::sort(mails, std::ranges::greater{}, &Common::MailInfo::mailId);
    return mails;
}


void MailModel::RecomputeNextExpireUt() noexcept
{
    _nextExpireUt = kNoExpire;
    for (const auto& [mailId, info] : _mails)
    {
        _nextExpireUt = std::min(_nextExpireUt, info.endUt);
    }
}
