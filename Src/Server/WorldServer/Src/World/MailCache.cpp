#include "pch.h"
#include "World/MailCache.h"


namespace
{
    [[nodiscard]] int64_t NowUt()
    {
        return std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
    }

    // 원문을 로그에 남기지 않으므로 길이가 같고 글만 다른 두 값을 이것으로 가른다. std::hash 가 아닌 이유: 구현마다 값이 달라
    // 실행·빌드끼리 비교할 수 없다.
    [[nodiscard]] uint32_t ShortHash(const std::string_view text) noexcept
    {
        uint32_t hash = 2166136261u;
        for (const char ch : text)
        {
            hash ^= static_cast<uint8_t>(ch);
            hash *= 16777619u;
        }
        return hash;
    }
}

bool MailCache::LoadFrom(const Core::DbResultSet& rows)
{
    _mails.clear();
    for (const auto& row : rows)
    {
        const auto mailIdValue = Core::GetInt64(row, 0);
        auto title = Core::GetString(row, 1);
        auto body = Core::GetString(row, 2);
        const auto sendUt = Core::GetInt64(row, 3);
        const auto endUt = Core::GetInt64(row, 4);
        if (!mailIdValue || !title || !body || !sendUt || !endUt)
        {
            LOG.Error(ELogCategory::Db, "우편 적재 컬럼 형태가 예상과 다르다");
            return false;
        }

        const Common::MailId mailId{*mailIdValue};
        _mails.emplace(mailId, Common::MailInfo{mailId, std::move(*title), std::move(*body), *sendUt, *endUt});
    }

    return true;
}

Common::ETaskVerifyResult MailCache::Verify(const Common::TaskRecord& task) const
{
    switch (static_cast<Common::ETaskType>(task.kind))
    {
    case Common::ETaskType::MailAdd:
        {
            // Prev 는 빈 값이라 New 의 mailId 가 캐시에 이미 있으면 어긋난 것이다.
            const auto mail = Common::ReadTask<Common::MailAddTask>(task);
            if (!mail)
            {
                return Common::ToVerifyResult(mail.error());
            }

            return mail->New().IsValid() && !mail->Prev().IsValid() && !_mails.contains(mail->New().mailId)
                ? Common::ETaskVerifyResult::Ok : Common::ETaskVerifyResult::Mismatch;
        }

    case Common::ETaskType::MailDel:
        {
            // Prev 는 지워진 원본 전체라 캐시의 그 우편과 통째로 같아야 한다(존은 이 Prev 로 되돌린다).
            const auto mail = Common::ReadTask<Common::MailDelTask>(task);
            if (!mail)
            {
                return Common::ToVerifyResult(mail.error());
            }

            if (mail->New().IsValid())
            {
                return Common::ETaskVerifyResult::Mismatch;
            }

            const auto it = _mails.find(mail->Prev().mailId);
            return it != _mails.end() && it->second == mail->Prev() ? Common::ETaskVerifyResult::Ok : Common::ETaskVerifyResult::Mismatch;
        }

    default:
        return Common::ETaskVerifyResult::UnknownKind;
    }
}

Common::TaskVerifyValues MailCache::DescribeForLog(const Common::TaskRecord& task) const
{
    // 제목·본문은 바이트 수와 짧은 해시만 적는다(원문을 남기지 않게). 해시가 있어야 길이가 같고 글만 달라 거절된 것도
    // Prev 와 Cached 가 다르게 찍힌다.
    const auto describe = [](const Common::MailInfo& info) {
        return info.IsValid() ? std::format("mailId={} titleBytes={} titleHash={:08x} bodyBytes={} bodyHash={:08x} sendUt={} endUt={}",
                                            info.mailId.Value(), info.title.size(), ShortHash(info.title), info.body.size(),
                                            ShortHash(info.body), info.sendUt, info.endUt)
                              : std::string("없음");
    };
    const auto describeCached = [&](const Common::MailId mailId) {
        const auto it = _mails.find(mailId);
        return it != _mails.end() ? describe(it->second) : std::format("mailId={} 없음", mailId.Value());
    };

    // Verify 와 같은 자리를 본다.
    switch (static_cast<Common::ETaskType>(task.kind))
    {
    case Common::ETaskType::MailAdd:
        if (const auto mail = Common::ReadTask<Common::MailAddTask>(task))
        {
            return {describe(mail->New()), describe(mail->Prev()), describeCached(mail->New().mailId)};
        }
        break;

    case Common::ETaskType::MailDel:
        if (const auto mail = Common::ReadTask<Common::MailDelTask>(task))
        {
            return {describe(mail->New()), describe(mail->Prev()), describeCached(mail->Prev().mailId)};
        }
        break;

    default:
        break;
    }

    return Common::TaskVerifyValues::Unreadable();
}

void MailCache::Apply(const Common::TaskRecord& task, const Common::PlayerId playerId, std::vector<Core::DbCommand>& commands)
{
    switch (static_cast<Common::ETaskType>(task.kind))
    {
    case Common::ETaskType::MailAdd:
        if (auto mail = Common::ReadTask<Common::MailAddTask>(task))
        {
            // mailId 는 존이 확정한 RUID 다(클라이언트가 벌써 이 id 로 들고 있다). DB 명령에 복사한 뒤 캐시로 옮긴다(본문 복사 한 번 줄임).
            auto info = std::move(*mail).TakeNew();
            commands.push_back(Core::DbCommand{"dbo.usp_mails_upsert",
                {info.mailId.Value(), playerId.Value(), info.title, info.body, info.sendUt, info.endUt}});
            const auto mailId = info.mailId;
            _mails.insert_or_assign(mailId, std::move(info));
        }
        break;

    case Common::ETaskType::MailDel:
        if (const auto mail = Common::ReadTask<Common::MailDelTask>(task))
        {
            const auto mailId = mail->Prev().mailId;
            _mails.erase(mailId);

            // 행을 지우지 않고 삭제 시각만 남긴다(mails.sql 규칙 5).
            commands.push_back(Core::DbCommand{"dbo.usp_mails_delete", {mailId.Value(), NowUt()}});
        }
        break;

    default:
        LOG.Warning(ELogCategory::Db, "알 수 없는 Mail 태스크")
            .KV("PlayerId", playerId).KV("TaskKind", task.kind);
        break;
    }
}

void MailCache::OutEnterZone(Common::W2ZEnterZone& packet) const
{
    // 순서와 양은 보내는 쪽이 정한다(FitMailsInFrame).
    packet.mails.clear();
    packet.mails.reserve(_mails.size());
    for (const auto& [mailId, info] : _mails)
    {
        packet.mails.push_back(info);
    }
}
