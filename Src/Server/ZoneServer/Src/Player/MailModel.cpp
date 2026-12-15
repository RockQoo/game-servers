#include "pch.h"
#include "Player/MailModel.h"

#include "Server/Common/Src/TaskKind.h"

#include "Server/Core/Src/Task/UnitOfWork.h"

MailModel::MailModel(std::vector<Common::MailInfo>&& initialMails)
{
    for (auto& info : initialMails)
    {
        const auto mailId = info.mailId;
        _mails.insert_or_assign(mailId, std::move(info));
    }

    RecomputeNextExpireUt();
}

EErrorCode MailModel::AddMail(Common::MailInfo&& info, const size_t maxCount, Core::UnitOfWork& unitOfWork)
{
    // 상한은 AddMail 에만 둔다: InsertMail(롤백)에 두면 꽉 찬 우편함에서 삭제를 되돌리지 못한다(롤백은 실패하면 안 된다).
    if (_mails.size() >= maxCount)
    {
        return EErrorCode::MailBoxFull;
    }

    // 전역 유일이라 겹칠 수 없지만 확인한다: 걸리면 발급기 고장 신호이고, 덮어쓰면 남의 우편이 사라진다.
    const Common::MailId mailId{Core::Ruid::Create()};
    info.mailId = mailId;

    if (!_mails.try_emplace(mailId, info).second)
    {
        return EErrorCode::MailAlreadyExists;
    }
    _nextExpireUt = std::min(_nextExpireUt, info.endUt);

    // 상태를 바꾼 뒤에만 기록한다(불변 규칙): 태스크 목록이 곧 적용된 변경이어야 역순 롤백이 맞다.
    unitOfWork.AddTask<Common::MailAddTask>(std::move(info), Common::MailInfo::kEmpty);

    return EErrorCode::Success;
}

EErrorCode MailModel::InsertMail(const Common::MailInfo& info, Core::UnitOfWork& unitOfWork)
{
    if (!_mails.try_emplace(info.mailId, info).second)
    {
        return EErrorCode::MailAlreadyExists;
    }

    _nextExpireUt = std::min(_nextExpireUt, info.endUt);
    unitOfWork.AddTask<Common::MailAddTask>(info, Common::MailInfo::kEmpty);

    return EErrorCode::Success;
}

EErrorCode MailModel::RemoveMail(const Common::MailId mailId, Core::UnitOfWork& unitOfWork, const bool /*isTimeout*/)
{
    const auto it = _mails.find(mailId);
    if (it == _mails.end())
    {
        return EErrorCode::MailNotFound;
    }

    if (EraseToTask(it, unitOfWork) <= _nextExpireUt)
    {
        RecomputeNextExpireUt();
    }

    return EErrorCode::Success;
}

int64_t MailModel::EraseToTask(const MailMap::iterator it, Core::UnitOfWork& unitOfWork)
{
    // 원본을 통째로 Prev 에 싣는다: 없으면 되돌린 우편이 제목·본문·기간 없이 살아난다.
    auto removed = std::move(_mails.extract(it).mapped());
    const int64_t endUt = removed.endUt;
    unitOfWork.AddTask<Common::MailDelTask>(Common::MailInfo::kEmpty, std::move(removed));
    return endUt;
}

EErrorCode MailModel::RemoveExpiredMails(const int64_t nowUt, const size_t maxCount, Core::UnitOfWork& unitOfWork)
{
    // extract 는 꺼낸 원소의 반복자만 무효로 만들어 꺼내기 전에 받은 다음 반복자로 이어 돈다.
    size_t removed = 0;
    for (auto it = _mails.begin(); it != _mails.end() && removed < maxCount;)
    {
        const auto next = std::next(it);
        if (it->second.endUt <= nowUt)
        {
            EraseToTask(it, unitOfWork);
            ++removed;
        }
        it = next;
    }

    // 0 통이면 읽기 잠금(HasExpired)과 이 쓰기 잠금 사이에 BASIC 이 먼저 지운 것이다(다음 만기도 그쪽이 다시 계산했다).
    if (removed > 0)
    {
        RecomputeNextExpireUt();
    }
    return EErrorCode::Success;
}

EErrorCode MailModel::PostponeAndRemoveExpiredMails(const int64_t nowUt, const size_t maxCount,
                                                    Core::UnitOfWork& unitOfWork)
{
    PostponeExpiry(nowUt);
    return RemoveExpiredMails(nowUt, maxCount, unitOfWork);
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

void MailModel::PostponeExpiry(const int64_t nowUt) noexcept
{
    // 연속 실패 n 번째면 2^(n-1)초 뒤(상한 kExpiryRetryMaxSec). 실패 Warning 도 이 간격으로만 남는다.
    const auto delaySec = std::min<int64_t>(int64_t{1} << std::min<uint32_t>(_expiryFailures, 6), kExpiryRetryMaxSec);
    _expiryRetryUt = nowUt + delaySec;
    ++_expiryFailures;
}

void MailModel::RecomputeNextExpireUt() noexcept
{
    _nextExpireUt = kNoExpire;
    for (const auto& [mailId, info] : _mails)
    {
        _nextExpireUt = std::min(_nextExpireUt, info.endUt);
    }
}
