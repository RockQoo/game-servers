#include "pch.h"
#include "Player/MailModel.h"

#include "Server/Common/Src/TaskKind.h"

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
    // 역순 롤백이 정확해진다. 추가의 Prev 는 "없었다"라서 빈 값(MailInfo::kEmpty)이다.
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

    // 지워진 것이 마침 가장 이른 만기였을 수 있다 -- 그러면 다음 만기를 다시 찾는다.
    if (EraseToTask(it, unitOfWork) <= _nextExpireUt)
    {
        RecomputeNextExpireUt();
    }

    return EErrorCode::Success;
}

int64_t MailModel::EraseToTask(const MailMap::iterator it, Core::UnitOfWork& unitOfWork)
{
    // 지워진 원본을 통째로 실어둔다(Prev) -- 이게 없으면 삭제를 되돌릴 수 없다(제목/본문/기간이
    // 사라진 우편이 부활한다). 맵에서 빼면서 옮기므로 복사가 없다.
    auto removed = std::move(_mails.extract(it).mapped());
    const int64_t endUt = removed.endUt;
    unitOfWork.AddTask<Common::MailDelTask>(Common::MailInfo::kEmpty, std::move(removed));
    return endUt;
}

EErrorCode MailModel::RemoveExpiredMails(const int64_t nowUt, const size_t maxCount, Core::UnitOfWork& unitOfWork)
{
    // 조회와 삭제가 이 함수 하나 안이라 호출부가 잡은 쓰기 잠금 한 번으로 끝난다 -- 그 사이에 BASIC 이
    // 끼어들 수 없다. 찾은 자리(반복자)에서 바로 꺼내므로 다시 찾지 않는다.
    // extract 는 꺼낸 원소의 반복자만 무효로 만들어서, 꺼내기 전에 다음 반복자를 받아 두면 이어서 돈다.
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

    // 하나도 못 지웠으면 호출부가 HasExpired(읽기 잠금)를 본 뒤 이 쓰기 잠금을 잡기 전에 BASIC 이 먼저 지운 것이다 --
    // 할 일이 없다(그 RemoveMail 이 다음 만기도 이미 다시 계산했다).
    // 지울 때마다 다음 만기를 다시 훑지 않고 끝에서 한 번만 한다(만료된 통을 연달아 지우면 매번 그 조건에 걸린다).
    if (removed > 0)
    {
        RecomputeNextExpireUt();
    }
    return EErrorCode::Success;
}

EErrorCode MailModel::PostponeAndRemoveExpiredMails(const int64_t nowUt, const size_t maxCount, Core::UnitOfWork& unitOfWork)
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
    // 연속 실패 n 번째면 2^(n-1)초 뒤(1, 2, 4 ... 상한 kExpiryRetryMaxSec). 실패 로그(ZoneUnitOfWork 소멸자 Warning)도 이 간격으로만 남는다.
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
